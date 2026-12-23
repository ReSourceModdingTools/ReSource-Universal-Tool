int dragMode = 0;
float threshold = -60, minLength = 80, pad = 5;
bool transient = true, removeQuiet = false, newSounds = true;
void split(float at)
{
    undo = clips;
    for (int i = 0, n = int(clips.size()); i < n; i++)
    {
        auto &item = clips[i];
        if (!item.chosen)
            continue;
        float offset = (at - item.delay) / item.stretch;
        if (offset <= 0 || offset >= item.end - item.start)
            continue;
        Clip tail = item;
        tail.start += offset;
        tail.delay = at;
        tail.name += " split";
        item.end = tail.start;
        clips.push_back(tail);
    }
}
std::vector<float> findCuts() const
{
    std::vector<float> cuts;
    const float floor = std::pow(10.f, threshold / 20);
    float last = 0, previous = 0;
    for (float t = 0; t < duration && cuts.size() < 128; t += .005f)
    {
        float level = 0;
        for (int j = 0; j < 24; j++)
        {
            float time = t + .005f * j / 24;
            level = std::max(level, std::abs(audio.sample(time)));
        }
        bool onset = level > floor && previous <= floor;
        bool rise = level > std::max(.03f, previous * 2);
        bool quiet = level <= floor && previous > floor;
        float at = t + (quiet ? pad : -pad) / 1000;
        if ((onset || (transient && rise) || (quiet && removeQuiet)) && at - last >= minLength / 1000 &&
            duration - at >= minLength / 1000)
        {
            last = at;
            cuts.push_back(zero ? audio.crossing(at) : at);
        }
        previous = level;
    }
    return cuts;
}
void snapEdges(int index)
{
    auto &it = clips[index];
    it.start = audio.crossing(it.start);
    it.end = std::max(it.start + .001f, audio.crossing(it.end));
}
int laneCaptureDrop = -1;
float dropTime = -1;
// Group numbered siblings without altering the order or selection of project clips.
static String takeStem(const String &name)
{
    auto split = name.find_last_of('_');
    if (split == String::npos || split + 1 == name.size() ||
        name.find_first_not_of("0123456789", split + 1) != String::npos)
        return {};
    return name.substr(0, split);
}
bool expandedMixer = false;
void clipTools()
{
    using namespace ImGui;
    const char *modes[] = {"Wave", "Spectrum", "Both"};
    ui::segmented("display", &view, modes, 3);
    next();
    if (pick("Fit"))
        zoom = 1;
    RSR_TUT_CONTROL("reaudition.sound.tool.fit");
    next();
    toggle("Grid", snap);
    RSR_TUT_BOOL("reaudition.sound.tool.grid", &snap);
    next();
    toggle("Zero crossings", zero);
    RSR_TUT_BOOL("reaudition.sound.tool.zero", &zero);
    next();
    toggle("Ripple", ripple);
    RSR_TUT_BOOL("reaudition.sound.tool.ripple", &ripple);
    if (!lanes && GetWindowWidth() > 975)
        next();
    toggle("Razor", razor);
    RSR_TUT_BOOL("reaudition.sound.tool.razor", &razor);
    next();
    if (pick("Split"))
        split(cursor);
    RSR_TUT_CONTROL("reaudition.sound.tool.split");
    next();
    toggle("Dynamic split", dynamic);
    RSR_TUT_BOOL("reaudition.sound.tool.dynamic", &dynamic);
    next();
    if (pick("Reverse"))
        for (auto &it : clips)
            if (it.chosen)
                it.reverse = !it.reverse;
    RSR_TUT_CONTROL("reaudition.sound.tool.reverse");
    next();
    if (pick("Undo"))
        restore();
    RSR_TUT_CONTROL("reaudition.sound.tool.undo");
    if (lanes)
        TextDisabled("In %.3f   Out %.3f   Zoom %.1fx", markIn, markOut, zoom);
}
#include "reaudition_lane_art.inl"
void timeline()
{
    if (native.decode && eventPreview && !clips.empty())
    {
        eventPreview = false;
        selectBankAudio(false);
    }
    if (duration <= 0 || clips.empty())
        return;
    using namespace ImGui;
    const bool studioLanes = lanes && tab == 0;
    bool compactLanes = lanes && studioConsole && !dynamic;
    if (!lanes)
        clipTools();
    bool splitMenu = dynamic && lanes && GetContentRegionAvail().x > 880;
    const bool example = studioLanes && !laneExample.sources.empty();
    // Studio rows own their full hit area. The editor scrolls the complete stack.
    if (studioLanes)
        PushStyleVar(ImGuiStyleVar_ItemSpacing, {5, 0});
    if (dynamic && !studioLanes)
        BeginChild("split preview", {0, std::max(150.f, GetContentRegionAvail().y - (splitMenu ? 35 : 80))});
    if (!lanes)
    {
        TextDisabled("In %.3f   Out %.3f   Zoom %.1fx", markIn, markOut, zoom);
        if (!audio.pcm.empty() && GetWindowWidth() > 735)
            next();
        if (!audio.pcm.empty())
            Text("%d Hz   %d channels   16 bit   Peak %.1f dBFS", audio.rate, audio.channels,
                 20 * std::log10(audio.maximum + .000001f));
    }
    auto &io = GetIO();
    float w = std::max(100.f, GetContentRegionAvail().x), span = duration / zoom,
          origin = std::clamp(cursor - span * .5f, 0.f, duration - span);
    if (studioLanes && zoom == 1 && span > 1.75f && span <= 2.f)
        span = 2.f;
    float gutter = lanes && w > 610 ? (compactLanes ? 180.f : 160.f) : 0;
    if (compactLanes)
    {
        auto m = GetCursorScreenPos();
        w -= studioLanes ? 27 : 23;
        if (studioLanes)
            GetWindowDrawList()->AddRectFilled({m.x + w, m.y}, {m.x + w + 1, m.y + GetContentRegionAvail().y}, grid);
        if (studioLanes)
        {
            SetCursorScreenPos({m.x + w + 1, m.y + 11});
            if (ui::icon_button("expand meters", Icon::ChevronRight, "Mixer meters"))
                expandedMixer = !expandedMixer;
            SetCursorScreenPos(m);
        }
        for (int c = 0; c < 2; ++c)
        {
            float x = m.x + w + (studioLanes ? 8 : 6) + c * 7, y = m.y + (studioLanes ? 44 : 10);
            float meterHeight = std::max(1.f, GetContentRegionAvail().y - (studioLanes ? 56 : 18));
            if (studioLanes)
                laneMeter(x, y, meterHeight, meterLevel("", c), peak);
            else
                meterBar(x, y, meterHeight, meterLevel("", c), 5);
        }
    }
    w -= gutter;
    if (gutter)
    {
        if (studioLanes && !compactLanes)
            labelAt({GetCursorScreenPos().x + 12, GetCursorScreenPos().y}, gutter - 12, 28, "Time selection", muted);
        else if (!compactLanes)
            labelAt(GetCursorScreenPos(), gutter, 28, "Time selection", ui::tok().dim);
        SetCursorPosX(GetCursorPosX() + gutter);
    }
    auto ruler = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    float rulerHeight = studioLanes && !compactLanes ? 31.f : 28.f;
    InvisibleButton("ruler", {w, rulerHeight});
    RSR_TUT_TARGET("reaudition.sound.timeline.ruler");
    float at = origin + std::clamp((io.MousePos.x - ruler.x) / w, 0.f, 1.f) * span;
    if (studioLanes)
        at = std::min(at, duration);
    if (snap)
        at = std::round(at * 20) / 20;
    if (zero)
        at = audio.crossing(at);
    if (IsItemActive())
    {
        if (studioLanes && razor && io.KeyAlt)
        {
            if (IsItemActivated())
                laneRazor[0] = at;
            laneRazor[1] = std::max(laneRazor[0], at);
        }
        else if (razor)
        {
            if (IsItemActivated())
                markIn = at;
            markOut = std::max(markIn, at);
            if (studioLanes)
                laneRazor = {markIn, markOut};
        }
        else
            cursor = at;
    }
    if (IsItemDeactivated() && device.handle && !razor)
        startPreview(cursor);
    if (studioLanes && razor)
        SetItemTooltip("Drag to select time. Alt-drag for a separate razor range.");
    if (IsItemHovered())
        zoom = std::clamp(zoom + io.MouseWheel, 1.f, 12.f);
    auto rulerX = [&](float t) {
        float offset = (w - (studioLanes && !compactLanes ? 1 : 0)) * (t - origin) / span;
        return ruler.x + (studioLanes ? std::round(offset) : offset);
    };
    if (studioLanes)
        d->AddRectFilled({ruler.x - 1, ruler.y}, {ruler.x, ruler.y + rulerHeight}, grid);
    d->PushClipRect(ruler, {ruler.x + w, ruler.y + rulerHeight}, true);
    if (!compactLanes)
    {
        float y = ruler.y + (studioLanes ? 30 : 28);
        ImU32 line = studioLanes ? laneBlue : blue;
        d->AddRectFilled({rulerX(markIn), ruler.y}, {rulerX(markOut), y}, tint(line, studioLanes ? .133f : .12f));
        for (float mark : {markIn, markOut})
        {
            float x = rulerX(mark);
            if (studioLanes)
                x += mark == markIn ? 1 : -1;
            d->AddLine({x, ruler.y}, {x, y}, line, 2);
        }
    }
    float interval = span > 1.75f && span <= 2.f ? .25f : span / 8;
    if (studioLanes)
        ui::push_font_small();
    else
        ui::push_font_mono();
    for (int i = 0; i < 8; i++)
    {
        char s[32];
        std::snprintf(s, sizeof s, "%.2f", origin + interval * i);
        float x = rulerX(interval * i + origin);
        d->AddLine({x, ruler.y + (studioLanes && !compactLanes ? 0 : 6)}, {x, ruler.y + rulerHeight}, grid);
        d->AddText({x + 5, ruler.y + 4}, studioLanes ? laneFaint : muted, s);
    }
    ui::pop_font();
    if (studioLanes && !compactLanes)
    {
        auto &active = clips[clip];
        float selectionEnd = active.delay + (active.end - active.start) * active.stretch;
        if (laneDragCursor >= 0)
            selectionEnd = laneDragCursor;
        d->AddRectFilled({rulerX(example ? .05f : active.delay), ruler.y + 22}, {rulerX(selectionEnd), ruler.y + 30},
                         tint(gold, .8f), 2);
        int sequence = 0;
        auto drawMark = [&](float time, const String &name) {
            float x = rulerX(time);
            d->AddLine({x, ruler.y}, {x, ruler.y + 21}, laneRed, 2);
            labelAt({x + 6, ruler.y}, 110, 21, std::to_string(++sequence) + " " + name, laneRed);
        };
        if (auto entry = actions.find(selected); entry != actions.end())
            for (const auto &action : entry->second)
                if (action.kind == "Marker")
                    drawMark(action.delay / 1000, action.target);
        for (auto &[time, name] : laneMarkers)
            drawMark(time, name);
    }
    d->PopClipRect();
    int visibleLanes =
        std::clamp(int(std::count_if(clips.begin(), clips.end(), [](const Clip &v) { return v.chosen; })), 1, 5);
    std::vector<Action> noEvent;
    auto &eventList = compactLanes && actions.contains(selected) ? actions.at(selected) : noEvent;
    auto actionLane = [&](const Action &a) {
        return compactLanes && ((a.kind != "Play" && (!studioLanes || a.kind != "Switch")) ||
                                std::none_of(clips.begin(), clips.end(),
                                             [&](const Clip &c) { return c.chosen && a.target == c.name; }));
    };
    int otherRows = int(std::count_if(eventList.begin(), eventList.end(), actionLane));
    std::vector<int> takes;
    String stem = takeStem(clips[clip].name);
    if (lanes && !stem.empty() && clips[clip].chosen)
        for (int j = 0; j < int(clips.size()); ++j)
            if (takeStem(clips[j].name) == stem)
                takes.push_back(j);
    std::sort(takes.begin(), takes.end(), [&](int a, int b) { return clips[a].name < clips[b].name; });
    bool pool = !compactLanes && takes.size() > 1;
    const auto *payload = GetDragDropPayload();
    int drop = payload && payload->IsDataType("RVSOUND") ? *static_cast<const int *>(payload->Data) : laneCaptureDrop;
    bool previewDrop = lanes && drop >= 0 && drop < int(clips.size());
    int tail = -1;
    if (studioLanes && pool)
        for (int j = 0; j < int(clips.size()); ++j)
            if (!clips[j].chosen && clips[j].name == stem + "_tail" &&
                clips[j].delay < clips[clip].delay + (clips[clip].end - clips[clip].start) * clips[clip].stretch &&
                clips[j].delay >= clips[clip].delay)
                tail = j;
    float rows = visibleLanes + int(pool) + .55f * std::min(otherRows, 3);
    float previewHeight = compactLanes ? 49.f : 0.f;
    float h = lanes ? std::max(compactLanes ? 40.f : 58.f,
                               (GetContentRegionAvail().y - previewHeight - 8) / rows - GetStyle().ItemSpacing.y)
                    : std::max(120.f, GetContentRegionAvail().y - 6);
    float actionHeight = h * .55f;
    if (studioLanes)
    {
        const float space = GetContentRegionAvail().y;
        if (compactLanes)
        {
            previewHeight = std::clamp(std::floor(space * .23f), 120.f, 185.f);
            h = std::clamp(std::floor((space - previewHeight) / rows), 72.f, 150.f);
            actionHeight = std::min(80.f, std::floor(h * .55f));
            previewHeight = std::max(previewHeight, space - visibleLanes * h - otherRows * actionHeight);
        }
        else
        {
            // Reserve the split controls and shortcut row, plus the full stack of take thumbnails.
            const float tools = dynamic ? (splitMenu ? 135.f : 80.f) : 0.f;
            const float poolHeight = pool ? 11 + takes.size() * std::max(44.f, GetFontSize() + 6) : 0.f;
            h = std::clamp(std::floor((space - tools - poolHeight) / visibleLanes), 100.f, 201.f);
        }
    }
    auto cuts = dynamic ? findCuts() : std::vector<float>{};
    if (example && dynamic)
        cuts = {.32f, .61f, .88f, 1.31f, 1.62f};
    float firstY = GetCursorScreenPos().y;
    float razorBottom = firstY;
    float lastY = firstY;
    int laneCount = 0;
    for (int i = 0, n = int(clips.size()); i < n; i++)
    {
        if (lanes ? !clips[i].chosen : i != clip)
            continue;
        PushID(i);
        bool grouped = lanes && i == clip && takes.size() > 1 && takeStem(clips[i].name) == stem;
        if (studioLanes && gutter)
        {
            auto top = GetCursorScreenPos();
            const auto &item = clips[i];
            float delay = item.delay * 1000;
            bool switching = false;
            if (auto found = actions.find(selected); found != actions.end())
                for (auto &a : found->second)
                    if (a.target == item.name)
                    {
                        delay = a.delay;
                        switching = a.kind == "Switch";
                        break;
                    }
            String subtitle = "Pre-delay " + compact(delay) + " ms";
            if (grouped)
                subtitle = String(mode == 'w'   ? "Switch "
                                  : mode == 'e' ? "Sequence "
                                                : "Random ") +
                           std::to_string(takes.size());
            else if (switching)
            {
                String name = item.name.substr(item.name.find_last_of('_') + 1);
                if (!name.empty())
                    name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
                subtitle = "Switch " + name;
            }
            laneLabel(top, gutter, h, i, "Play", subtitle, compactLanes);
            SetCursorScreenPos({top.x + gutter, top.y});
        }
        else if (gutter)
        {
            auto top = GetCursorScreenPos();
            d->AddLine({top.x + gutter - 5, top.y}, {top.x + gutter - 5, top.y + h}, grid);
            SetCursorScreenPos({top.x, top.y + h * .5f - 25});
            if (pick("Play", false, gutter - 12, Icon::Play))
            {
                clip = i;
                eventPreview = false;
                if (native.decode)
                    selectBankAudio(true);
                else
                    play();
            }
            RSR_TUT_CONTROL_N("reaudition.sound.lane.play.", clips[i].name.c_str());
            String subtitle = "Pre-delay " + compact(clips[i].delay * 1000) + " ms";
            if (i == clip && takes.size() > 1)
                subtitle = String(mode == 'w'   ? "Switch "
                                  : mode == 'e' ? "Sequence "
                                                : "Random ") +
                           std::to_string(takes.size());
            else if (clips[i].loops > 1)
                subtitle = "Loop " + std::to_string(clips[i].loops);
            labelAt({top.x + 6, top.y + h * .5f + 2}, gutter - 10, 20, subtitle, ui::tok().dim);
            SetCursorScreenPos({top.x + gutter, top.y});
        }
        auto p = GetCursorScreenPos();
        if (studioLanes)
        {
            lastY = p.y;
            ++laneCount;
            d->AddLine({p.x - gutter, p.y - 1}, {p.x + w, p.y - 1}, grid);
        }
        const auto &current = clips[i];
        if (studioLanes && razor && laneRazor[0] < current.delay + (current.end - current.start) * current.stretch &&
            laneRazor[1] > current.delay)
            razorBottom = p.y + h - 4;
        InvisibleButton("clip", {w, h});
        if (i == clip)
            RSR_TUT_TARGET("reaudition.sound.timeline.clip");
        if (!IsItemVisible() && !(studioLanes && pool && i == clip))
        {
            PopID();
            continue;
        }
        auto &it = clips[i];
        if (studioLanes && IsItemVisible())
            requestOverview(it.asset);
        auto X = rulerX;
        float a = X(it.delay), b = X(it.delay + (it.end - it.start) * it.stretch);
        if (studioLanes)
            b = a + std::round((it.end - it.start) * it.stretch * (w - int(!compactLanes)) / span);
        d->PushClipRect(p, {p.x + w, p.y + h}, true);
        if (!studioLanes)
            d->AddRectFilled(p, {p.x + w, p.y + h}, dark);
        for (int j = 1; !studioLanes && j < 8; j++)
            d->AddLine({p.x + w * j * interval / span, p.y}, {p.x + w * j * interval / span, p.y + h}, tint(ink, .06f));
        float inset = lanes ? std::clamp(h * (compactLanes ? .085f : .045f), 4.f, 14.f) : 4.f;
        if (studioLanes)
            inset = compactLanes ? 14.f : 10.f;
        float bottom = p.y + h - inset - int(studioLanes && !compactLanes), top = p.y + inset;
        if (studioLanes && !compactLanes && i == clip)
            d->AddRect({a - 1, top - 1}, {b + 1, bottom + 1}, tint(lightGold, .333f), 6);
        ImU32 fill = tint(gold, i == clip ? .145f : .075f);
        if (studioLanes)
            fill = compactLanes ? (i == clip ? IM_COL32(42, 36, 24, 255) : IM_COL32(32, 28, 22, 255))
                                : (i == clip ? IM_COL32(49, 42, 25, 255) : IM_COL32(35, 31, 23, 255));
        d->AddRectFilled({a, top}, {b, bottom}, fill, studioLanes ? 5.f : 6.f);
        float start = std::max(p.x, a), end = std::min(p.x + w, b);
        float length = std::max(1.f, b - a);
        if (view != 0)
        {
            float sh = (bottom - top - 20) * (view == 2 ? .44f : 1.f);
            spectrumStrip(it, {start, bottom - sh}, end - start, sh, (start - a) / length, (end - a) / length);
        }
        if (studioLanes && view == 0)
        {
            ImVec2 wavePos{a + 1, top + (compactLanes ? 1 : 21)};
            float waveHeight = bottom - wavePos.y - 1;
            d->PushClipRect({a + 1, top + 1}, {b - 1, bottom - 1}, true);
            if (example)
            {
                LaneWave wave = compactLanes ? LaneWave(int(LaneWave::PlayCore) + std::min(i, 2))
                                : i == 0     ? LaneWave::Core
                                : i == 1     ? LaneWave::Tail
                                             : LaneWave::Mech;
                laneExampleWave(wave, wavePos, length - int(!compactLanes && i == 0), waveHeight, tint(gold, .55f));
            }
            else
                laneTrace(it, wavePos, length, waveHeight, tint(gold, .55f), 2.2f);
            d->PopClipRect();
        }
        else if (view != 1)
        {
            float space = (bottom - top - 19) * (view == 2 ? .56f : 1.f);
            float mid = top + 19 + space * .5f;
            for (float x = start; x < end; ++x)
            {
                float t = (x - a) / length;
                float r = amplitude(it, it.reverse ? 1 - t : t, length) * space * .5f;
                if (r > 0)
                    d->AddRectFilled({x, mid - r}, {x + 1, mid + r}, tint(gold, .84f));
            }
        }
        d->AddRect({a, top}, {b, bottom},
                   i == clip ? (studioLanes && !compactLanes ? lightGold : gold)
                             : tint(gold, studioLanes && compactLanes ? .333f : .4f),
                   studioLanes ? 5.f : 6.f);
        String name = grouped ? stem : it.name;
        if (!studioLanes)
            labelAt({start + 8, top}, end - start - 16, 19, name + (it.reverse ? "   Reversed" : ""), lightGold);
        if (lanes && !compactLanes && end > start)
        {
            float y = top + (bottom - top) * std::clamp((12.f - it.gain) / 54.f, .05f, .95f);
            if (studioLanes)
                y = std::round(y) + 1;
            d->AddLine({start, y}, {end, y}, tint(lightGold, .6f), 1.5f);
            if (grouped)
            {
                auto selectedTake = std::find(takes.begin(), takes.end(), i);
                String badge =
                    "take " + std::to_string(selectedTake - takes.begin() + 1) + " of " + std::to_string(takes.size());
                if (studioLanes)
                {
                    float bw = CalcTextSize(badge.c_str()).x + 16;
                    d->AddRectFilled({end - bw - 8, bottom - 26}, {end - 8, bottom - 5}, IM_COL32(24, 24, 27, 255), 10);
                    d->AddRectFilled({b - 5, top + 1}, {b - 1, bottom - 1}, lightGold);
                }
                if (studioLanes)
                    labelAt({start + 4, bottom - 26}, end - start - 20, 20, badge, muted, 1);
                else
                    labelAt({start + 4, bottom - 23}, end - start - 12, 20, badge, ink, 1);
            }
        }
        if (dynamic && it.chosen &&
            (!studioLanes || (it.delay <= markOut && it.delay + (it.end - it.start) * it.stretch >= markOut)))
            for (float cut : cuts)
                if (X(cut) > start && X(cut) < end)
                    for (float y = top; y < bottom; y += studioLanes ? 5 : 6)
                        d->AddLine({X(cut), y}, {X(cut), y + 3}, studioLanes ? laneBlue : blue);
        auto fadeX = [&](int edge) {
            return edge ? b - it.fadeOut * w / span : a + it.fadeIn * w / span;
        };
        for (int edge = 0; edge < 2; ++edge)
        {
            float x = edge ? b : a, handle = fadeX(edge);
            if (std::abs(handle - x) < 3 && (i != clip || compactLanes || studioLanes))
                continue;
            if (studioLanes)
            {
                handle = std::round(handle);
                laneFade(d, x, handle, top, bottom, edge != 0, it.shape, example);
            }
            else
            {
                ImVec2 points[33];
                for (int j = 0; j <= 32; ++j)
                {
                    float t = j / 32.f, gain = Clip::fadeGain(it.shape, t);
                    points[j] = {std::lerp(x, handle, t), std::lerp(bottom, top + 5, gain)};
                }
                d->AddPolyline(points, 33, lightGold, 0, 1.5f);
                d->AddCircleFilled({handle, top + 5}, 4.f, lightGold);
            }
            if (studioLanes && edge && grouped && !compactLanes && it.fadeOut > 0)
            {
                if (tail >= 0)
                {
                    const auto &layer = clips[tail];
                    float l = X(layer.delay), r = l + std::round((layer.end - layer.start) * layer.stretch * w / span);
                    d->AddRectFilled({l, top}, {r, bottom}, tint(gold, .09f), 5);
                    if (example)
                        laneExampleWave(LaneWave::Overlap, {l + 1, top + 21}, r - l - 1, bottom - top - 22,
                                        tint(gold, .55f));
                    else
                        laneTrace(layer, {l + 1, top + 21}, r - l - 1, bottom - top - 22, tint(gold, .55f));
                    d->AddRect({l, top}, {r, bottom}, tint(gold, .4f), 5);
                    float level = top + std::round((12 - layer.gain) * (bottom - top) / 54) + 1;
                    d->AddLine({l, level}, {r, level}, tint(lightGold, .6f), 1.5f);
                    for (int e = 0; e < 2; ++e)
                    {
                        float fx = e ? r - layer.fadeOut * w / span : l + layer.fadeIn * w / span;
                        laneFade(d, e ? r : l, std::round(fx), top, bottom, e != 0, layer.shape, example);
                    }
                    d->PushClipRect({l, top}, {b, bottom}, true);
                    for (float y = top; y < bottom + b - l; y += 11)
                        d->AddLine({l, y}, {b, y - (b - l)}, tint(lightGold, .2f), 5);
                    d->PopClipRect();
                    d->AddRect({l, top}, {b, bottom}, tint(lightGold, .5f));
                    labelAt({l + 6, top + 3}, r - l - 8, 20, layer.name, lightGold);
                }
                laneTag({b + 8, top + 2}, p.x + w,
                        "Fade out " + number(it.fadeOut * 1000, "%.0f ms") + "  fade_out_ms");
            }
            else if (edge && grouped && !compactLanes && it.fadeOut > 0)
            {
                String fade = "Fade out  " + number(it.fadeOut * 1000, "%.0f ms");
                float size = CalcTextSize(fade.c_str()).x + 14;
                if (handle + 12 + size < p.x + w)
                {
                    d->AddRectFilled({handle + 10, top + 2}, {handle + 10 + size, top + 24}, dark, 4);
                    labelAt({handle + 17, top + 2}, size - 14, 22, fade, ink);
                }
            }
            if (IsItemHovered() && std::abs(io.MousePos.x - handle) < 8 && io.MousePos.y < top + 18)
                SetTooltip("%s   %.1f ms", edge ? "Fade out" : "Fade in", 1000 * (edge ? it.fadeOut : it.fadeIn));
        }
        if (studioLanes)
        {
            // Foreground labels stay readable over the fade masks and gain line.
            ui::push_font_small();
            if (grouped && !compactLanes)
                name += String(mode == 'w'   ? " Switch "
                               : mode == 'e' ? " Sequence "
                                             : " Random ") +
                        std::to_string(takes.size());
            if (it.reverse)
                name += "   reversed preview";
            labelAt({start + (compactLanes ? 11 : 9), top + (compactLanes ? 6 : 3)}, end - start - 16, 19, name,
                    lightGold);
            float right = end - 7;
            auto badge = [&](const String &caption, Icon glyph = Icon::None) {
                float extra = glyph == Icon::None ? 0.f : 15.f;
                float size = CalcTextSize(caption.c_str()).x + 16 + extra;
                if (right - size <= start)
                    return;
                d->AddRectFilled({right - size, bottom - 26}, {right, bottom - 5}, IM_COL32(24, 24, 27, 255), 10);
                if (extra)
                    ui::draw_icon(d, glyph, {right - size + 12, bottom - 16}, 11, muted);
                labelAt({right - size + extra, bottom - 26}, size - extra, 21, caption, muted, .5f);
                right -= size + 4;
            };
            if (!compactLanes && it.reverse)
            {
                badge(compact(it.pitch) + " st");
                badge("Reversed", Icon::Refresh);
            }
            if (!compactLanes && it.loops > 1)
                badge("Loop " + std::to_string(it.loops), Icon::Refresh);
            ui::pop_font();
        }
        if (razor && !studioLanes)
        {
            d->AddRectFilled({X(markIn), p.y}, {X(markOut), p.y + h}, tint(red, .16f));
            for (float mark : {markIn, markOut})
                d->AddLine({X(mark), p.y}, {X(mark), p.y + h}, red);
            if (markOut > markIn && X(markIn) > start && X(markIn) < end)
            {
                String rangeText = "Razor  " + number(markIn, "%.2f") + " to " + number(markOut, "%.2f s");
                float x = X(markIn) + 4;
                float labelWidth = std::min(p.x + w - x, CalcTextSize(rangeText.c_str()).x + 14);
                if (labelWidth > 65)
                {
                    d->AddRectFilled({x, bottom - 25}, {x + labelWidth, bottom - 2}, dark, 3);
                    labelAt({x + 7, bottom - 25}, labelWidth - 14, 23, rangeText, ink);
                }
            }
        }
        if (!studioLanes)
            playhead(X(cursor), p.y, p.y + h);
        d->PopClipRect();
        if (IsItemActivated())
        {
            clip = i;
            if (native.decode && it.asset != decodedId)
            {
                selectBankAudio(false);
                PopID();
                break;
            }
            undo = clips;
            bool title = io.MousePos.y < top + 18;
            dragMode = io.KeyAlt                                         ? 5
                       : title && std::abs(io.MousePos.x - fadeX(0)) < 8 ? 3
                       : title && std::abs(io.MousePos.x - fadeX(1)) < 8 ? 4
                       : std::abs(io.MousePos.x - a) < 10                ? (title ? 3 : 1)
                       : std::abs(io.MousePos.x - b) < 10                ? (title ? 4 : 2)
                       : title                                           ? 6
                       : io.KeyShift                                     ? 7
                                                                         : 0;
        }
        if (IsItemActive() && IsMouseDragging(0))
        {
            float dx = io.MouseDelta.x * span / w;
            if (dragMode == 1)
            {
                float old = it.start;
                it.start = std::clamp(old + dx, 0.f, std::max(0.f, it.end - .001f));
                it.delay = std::max(0.f, it.delay + it.start - old);
            }
            else if (dragMode == 2)
                it.end = std::max(it.start + .001f, it.end + dx);
            else if (dragMode == 3)
                it.fadeIn = std::max(0.f, it.fadeIn + dx);
            else if (dragMode == 4)
                it.fadeOut = std::max(0.f, it.fadeOut - dx);
            else if (dragMode == 5)
                it.slip += dx;
            else if (dragMode == 6)
                it.gain = std::clamp(it.gain - io.MouseDelta.y * .1f, gainFloorDb, gainCeilDb);
            else if (dragMode == 7)
                cursor = at;
            else
            {
                for (auto &other : clips)
                    if (&other == &it || (ripple && other.delay > it.delay))
                        other.delay = std::max(0.f, other.delay + dx);
            }
        }
        if (IsItemClicked() && dragMode == 0)
            cursor = at;
        bool released = IsItemDeactivated();
        if (pool && i == clip && takeStem(it.name) == stem)
        {
            pool = false;
            auto row = GetCursorScreenPos();
            if (studioLanes && gutter)
            {
                d->AddLine({row.x, row.y - 1}, {row.x + w + gutter, row.y - 1}, grid);
                laneLabel(row, gutter, h * .93f, i, "Takes", std::to_string(takes.size()) + " pool entries, weights",
                          false);
                row.y += 6;
            }
            else if (gutter)
            {
                labelAt({row.x + 8, row.y + h * .5f - 19}, gutter - 12, 20, "Takes", ink);
                labelAt({row.x + 8, row.y + h * .5f}, gutter - 12, 20, std::to_string(takes.size()) + " pool entries",
                        muted);
            }
            float slot = std::max(GetFontSize() + 6, studioLanes ? 44.f : h / takes.size());
            int chosenTake = i;
            for (int k = 0; k < int(takes.size()); ++k)
            {
                int idx = takes[k];
                if (studioLanes)
                    requestOverview(clips[idx].asset);
                ImVec2 pos{row.x + gutter, row.y + slot * k};
                SetCursorScreenPos(pos);
                PushID(idx);
                float cw = std::clamp(w * (clips[idx].end - clips[idx].start) / span, 1.f, w);
                if (studioLanes)
                {
                    cw = std::round(cw);
                    if (example && k < 4)
                        cw = std::round((w - 1) * (.42f - .02f * k) / span);
                }
                if (InvisibleButton("take", {cw, slot - (studioLanes ? 4 : 3)}))
                    chosenTake = idx;
                if (studioLanes && idx == clip)
                    d->AddRect({pos.x - 1, pos.y - 1}, {pos.x + cw + 1, pos.y + 41}, tint(lightGold, .333f), 6);
                d->AddRectFilled(pos, GetItemRectMax(),
                                 tint(gold, idx == clip   ? .165f
                                            : studioLanes ? .094f
                                                          : .07f),
                                 5);
                d->AddRect(pos, GetItemRectMax(), idx == clip || IsItemHovered() ? lightGold : tint(gold, .4f), 5);
                float title = std::min(cw, CalcTextSize(clips[idx].name.c_str()).x + 14);
                if (studioLanes)
                    ui::push_font_small();
                labelAt({pos.x + (studioLanes ? 9 : 6), pos.y + (studioLanes ? 3 : 0)}, title - 12,
                        studioLanes ? 18 : slot - 3, clips[idx].name, lightGold);
                if (studioLanes)
                    ui::pop_font();
                if (studioLanes)
                {
                    d->AddLine({pos.x, pos.y + 11}, {pos.x + cw, pos.y + 11}, tint(lightGold, .6f), 1.5f);
                    if (example && k < 4)
                        laneExampleWave(LaneWave(int(LaneWave::Take1) + k), {pos.x + 1, pos.y + 21}, cw - int(k < 2),
                                        18, tint(gold, .55f));
                    else
                        laneTrace(clips[idx], {pos.x + 1, pos.y + 21}, cw - 1, 18, tint(gold, .55f));
                }
                else if (cw - title > 12)
                    waveStrip(clips[idx], {pos.x + title, pos.y + 2}, cw - title - 6, slot - 7);
                if (idx == clip)
                    d->AddRectFilled({pos.x + cw - 4, pos.y + 1}, {pos.x + cw, pos.y + slot - 4}, lightGold);
                SetItemTooltip("%s   Weight %.1f", clips[idx].name.c_str(), clips[idx].weight);
                PopID();
            }
            SetCursorScreenPos({row.x, row.y + slot * takes.size() + (studioLanes ? 5 : 0)});
            Dummy({0, 0});
            if (chosenTake != i)
            {
                if (!clips[chosenTake].chosen)
                {
                    clips[i].chosen = false;
                    clips[chosenTake].chosen = true;
                }
                clip = chosenTake;
                eventPreview = false;
                if (native.decode)
                    selectBankAudio(false);
            }
        }
        if (released && io.KeyCtrl && i < int(undo.size()))
            clips.push_back(undo[i]);
        if (released && zero)
        {
            snapEdges(i);
        }
        PopID();
    }
    for (int j = 0; j < int(eventList.size()); ++j)
    {
        auto &a = eventList[j];
        if (!actionLane(a))
            continue;
        auto p = GetCursorScreenPos();
        PushID(j);
        float ah = actionHeight;
        if (InvisibleButton("action lane", {w + gutter, ah}))
        {
            actionIndex = j;
            studioDetails = true;
        }
        RSR_TUT_TARGET("reaudition.sound.lane.action_row");
        SetItemTooltip("Edit action or drag to change delay");
        if (IsItemActive() && IsMouseDragging(0))
        {
            actionIndex = j;
            a.delay = std::clamp(at * 1000, 0.f, rsr::MilesBankProfile::delay_ms_max);
        }
        if (studioLanes)
        {
            d->AddLine({p.x, p.y - 1}, {p.x + w + gutter, p.y - 1}, grid);
            d->AddLine({p.x + gutter - 1, p.y}, {p.x + gutter - 1, p.y + ah}, grid);
            if (a.kind == "Set RTPC")
                laneCurveIcon(d, {p.x + 22, p.y + ah * .5f}, muted);
            else
                ui::draw_icon(d, a.kind == "Break" ? Icon::Close : Icon::Graph, {p.x + 22, p.y + ah * .5f}, 14, muted);
        }
        labelAt({p.x + (studioLanes ? 37 : 8), p.y}, gutter - (studioLanes ? 40 : 12), ah, a.kind, ink);
        p.x += gutter;
        d->PushClipRect(p, {p.x + w, p.y + ah}, true);
        if (!studioLanes)
            d->AddRectFilled(p, {p.x + w, p.y + ah}, dark);
        for (int k = 1; !studioLanes && k < 8; ++k)
            d->AddLine({p.x + w * k * interval / span, p.y}, {p.x + w * k * interval / span, p.y + ah}, grid);
        float x = rulerX(a.delay / 1000);
        ImU32 color = lightGold;
        String title = a.target + (a.kind == "Set RTPC" ? "  " + number(a.value) : "");
        float len = CalcTextSize(title.c_str()).x + 24;
        if (studioLanes)
        {
            float y = p.y + ah / 2;
            laneBolt(d, {x + 6, y}, gold);
        }
        else
            ui::draw_icon(d, a.kind == "Break" ? Icon::Stop : Icon::Sliders, {x + 6, p.y + ah / 2}, 12, gold);
        labelAt({x + 18, p.y}, len - 12, ah, title, color);
        if (!studioLanes)
            playhead(rulerX(cursor), p.y, p.y + ah);
        d->PopClipRect();
        PopID();
    }
    if (studioLanes)
    {
        float bottom = GetCursorScreenPos().y - 1;
        d->AddLine({ruler.x - gutter, bottom}, {ruler.x + w, bottom}, grid);
        d->PushClipRect(ruler, {ruler.x + w, bottom}, true);
        if (!compactLanes && razor && razorBottom > firstY)
        {
            float x = rulerX(laneRazor[0]), edge = rulerX(laneRazor[1]);
            d->AddRectFilled({x, firstY}, {edge, razorBottom}, tint(laneRed, .11f));
            for (float j : {x + 1, edge - 1})
                d->AddLine({j, firstY}, {j, razorBottom}, laneRed, 2);
            String title = "Razor " + number(laneRazor[0]) + " to " + number(laneRazor[1]) + " s on " +
                           std::to_string(laneCount) + " lanes";
            laneTag({x + 6, razorBottom - 28}, ruler.x + w, title, laneRed);
        }
        if (!compactLanes && razor && lastY >= razorBottom && laneCount)
        {
            float splitX = rulerX(cursor);
            if (previewDrop && !payload)
                splitX = rulerX(laneSplitHover);
            else if (io.MousePos.y > lastY && io.MousePos.y < bottom && IsWindowHovered())
                splitX = rulerX(at);
            d->AddLine({splitX, lastY + 3}, {splitX, bottom - 3}, laneRed, 2);
            laneTag({splitX + 6, bottom - 34}, ruler.x + w, "S split at cursor");
        }
        float head = rulerX(laneDragCursor >= 0 ? laneDragCursor : cursor) + .5f;
        playhead(head, compactLanes ? ruler.y : firstY - 1, bottom);
        if (!compactLanes)
            d->AddTriangleFilled({head - 7, firstY - 7}, {head + 7, firstY - 7}, {head, firstY + 3}, lightGold);
        d->PopClipRect();
    }
    if (previewDrop)
    {
        auto p = GetCursorScreenPos();
        if (std::any_of(clips.begin(), clips.end(), [](const Clip &it) { return it.chosen; }))
            p.y -= h + GetStyle().ItemSpacing.y;
        else
            Dummy({w + gutter, h});
        if (payload && payload->IsDataType("RVSOUND"))
            dropTime = std::clamp(origin + (io.MousePos.x - ruler.x) * span / w, 0.f, duration);
        if (studioLanes)
            p.y += compactLanes ? 14 : 10;
        float boxHeight = studioLanes ? h - (compactLanes ? 28.f : 21.f) : h;
        float x = std::clamp(rulerX(dropTime >= 0 ? dropTime
                                    : studioLanes ? clips[drop].delay
                                                  : cursor),
                             p.x + gutter, p.x + gutter + w - 1);
        float end = std::min(p.x + gutter + w, x + std::max(150.f, (clips[drop].end - clips[drop].start) * w / span));
        if (studioLanes)
        {
            end = std::round(end);
            d->AddRectFilled({x, p.y}, {end, p.y + boxHeight}, tint(lightGold, .078f), 6);
            for (float j = p.y + 4; j < p.y + boxHeight - 3; j += 10)
                for (float edge : {x + 1, end - 1})
                    d->AddLine({edge, j}, {edge, std::min(j + 6, p.y + boxHeight - 3)}, lightGold, 2);
            for (float edge : {x + 5, end - 5})
                for (float y : {p.y + 5, p.y + boxHeight - 5})
                {
                    float startAngle =
                        (edge == x + 5 ? (y == p.y + 5 ? 2.f : 1.f) : (y == p.y + 5 ? 3.f : 0.f)) * 1.570796f;
                    d->PathArcTo({edge, y}, 4, startAngle, startAngle + 1.570796f, 5);
                    d->PathStroke(lightGold, 0, 2);
                }
            for (float j = x + 5; j < end - 4; j += 10)
                for (float y : {p.y + 1, p.y + boxHeight - 1})
                    d->AddLine({j, y}, {std::min(j + 6, end - 4), y}, lightGold, 2);
        }
        else
        {
            for (float j = p.y; j < p.y + boxHeight; j += 9)
                for (float edge : {x, end})
                    d->AddLine({edge, j}, {edge, std::min(j + 5, p.y + boxHeight)}, lightGold, 2);
            d->AddRectFilled({x, p.y}, {end, p.y + boxHeight}, tint(gold, .09f), 6);
            for (float j = x; j < end; j += 9)
                for (float y : {p.y, p.y + boxHeight})
                    d->AddLine({j, y}, {std::min(j + 5, end), y}, lightGold, 2);
        }
        float center = p.y + boxHeight * .5f;
        String hint = "Drop " + clips[drop].name + " as Play layer";
        if (studioLanes)
        {
            center = std::min(center, p.y + boxHeight - 63);
            laneTag({x + 10, center - 10}, p.x + gutter + w, "+ " + hint);
            float width = std::min(p.x + gutter + w - x - 10, CalcTextSize(clips[drop].name.c_str()).x + 92);
            if (width > 95)
            {
                ImVec2 pos{x + 10, center + 26};
                d->AddRectFilled(pos, {pos.x + width, pos.y + 33}, IM_COL32(24, 24, 27, 246), 5);
                d->AddRect(pos, {pos.x + width, pos.y + 33}, lightGold, 5);
                if (example)
                    laneExampleWave(LaneWave::Drag, {pos.x + 11, pos.y + 7}, 60, 20, tint(gold, .8f));
                else
                    laneTrace(clips[drop], {pos.x + 11, pos.y + 7}, 60, 20, tint(gold, .8f));
                labelAt({pos.x + 78, pos.y}, width - 82, 33, clips[drop].name, ink);
            }
        }
        else
        {
            float hintWidth = std::min(CalcTextSize(hint.c_str()).x + 14, p.x + gutter + w - x);
            d->AddRectFilled({x + 3, center - 25}, {x + hintWidth, center}, dark, 4);
            labelAt({x + 8, center - 25}, hintWidth - 10, 25, hint, ink);
            waveStrip(clips[drop], {x + 5, center + 4}, end - x - 10, std::min(32.f, h * .5f - 6));
        }
    }
    if (studioLanes && compactLanes && w > 320)
    {
        lanePreview(w + gutter, previewHeight);
    }
    else if (previewHeight > 0 && duration > 0)
        auditionStrip(w + gutter, previewHeight);
    if (studioLanes)
        PopStyleVar();
    if (dynamic)
    {
        if (!studioLanes)
            EndChild();
        if (studioLanes && splitMenu)
        {
            laneSplitTools(cuts.size());
        }
        else
        {
            toggle("Transients", transient);
            RSR_TUT_TARGET("reaudition.sound.split.transients");
            next();
            toggle("Remove silence", removeQuiet);
            RSR_TUT_BOOL("reaudition.sound.split.remove_silence", &removeQuiet);
            next();
            toggle("New sounds", newSounds);
            next();
            if (splitMenu && pick("Split settings", false, 0, Icon::Sliders))
                OpenPopup("split settings");
            if (!splitMenu || BeginPopup("split settings"))
            {
                knob("Silence dB", threshold, -96, 0, 82, blue, "Silence");
                RSR_TUT_TARGET("reaudition.sound.split.silence");
                next();
                knob("Min length ms", minLength, 10, 500, 88, blue, "Min ms");
                RSR_TUT_TARGET("reaudition.sound.split.minimum");
                next();
                knob("Pad ms", pad, 0, 100, 80, blue, "Pad ms");
                RSR_TUT_TARGET("reaudition.sound.split.pad");
                if (splitMenu)
                    EndPopup();
            }
            next();
            Text("%zu splits previewed", cuts.size());
        }
        if (!studioLanes || !splitMenu)
            next();
        const bool applySplits = studioLanes && splitMenu ? laneApply() : pick("Apply splits", true);
        RSR_TUT_CONTROL("reaudition.sound.split.apply");
        if (applySplits)
        {
            auto old = clips;
            for (auto it = cuts.rbegin(); it != cuts.rend(); ++it)
                split(*it);
            for (size_t i = old.size(); i < clips.size(); i++)
            {
                if (newSounds)
                    clips[i].name += " " + std::to_string(i - old.size() + 1);
                else
                    clips[i].name = old[clip].name;
            }
            if (removeQuiet)
            {
                auto quiet = [&](auto &it) {
                    if (!it.chosen)
                        return false;
                    for (int i = 1; i < 32; i++)
                    {
                        float t = it.start + (it.end - it.start) * i / 32;
                        if (std::abs(audio.sample(t)) > std::pow(10.f, threshold / 20))
                            return false;
                    }
                    return true;
                };
                std::erase_if(clips, quiet);
                if (clips.empty())
                    clips = old;
                clip = 0;
            }
            undo = old;
            dynamic = false;
        }
    }
}
struct Step
{
    String label, key;
    float value, lo, hi;
    bool enabled = true;
};
std::vector<Step> steps = {{"Trim silence", "start_ms  end_ms", -60, -96, 0},
                           {"Normalize", "conversion normalize", -1, -60, 0},
                           {"Fades", "fade_out_ms", 30, 0, 500},
                           {"High-pass", "highpass_hz", 40, 20, 24000},
                           {"Pitch random", "pitch_random_st", 1, 0, 12},
                           {"Loudness match", "Baked WAV", -16, -48, 0},
                           {"Rename", "names", 0, 0, 1}};
int stepKind = 0;
void applyBatchSteps()
{
    undo = clips;
    int num = 0;
    for (auto &it : clips)
        if (it.chosen)
        {
            bool complete = true;
            for (auto &step : steps)
                if (step.enabled)
                {
                    float v = step.value;
                    if (step.label == "Trim silence")
                    {
                        if (audio.pcm.empty() || (native.decode && it.asset != decodedId))
                        {
                            complete = false;
                            continue;
                        }
                        float limit = linear(v);
                        int first = std::clamp(int(it.start * audio.rate), 0, int(audio.pcm.size()));
                        int last = std::clamp(int(it.end * audio.rate), first, int(audio.pcm.size()));
                        while (first < last && std::abs(audio.pcm[first]) < limit)
                            ++first;
                        while (last > first && std::abs(audio.pcm[last - 1]) < limit)
                            --last;
                        if (last > first)
                        {
                            it.delay += float(first) / audio.rate - it.start;
                            it.start = float(first) / audio.rate;
                            it.end = float(last) / audio.rate;
                        }
                    }
                    if (step.label == "Normalize" || step.label == "Loudness match")
                    {
                        if (audio.pcm.empty() || (native.decode && it.asset != decodedId))
                        {
                            complete = false;
                            continue;
                        }
                        Audio segment;
                        segment.rate = audio.rate;
                        int first = std::clamp(int(it.start * audio.rate), 0, int(audio.pcm.size()));
                        int last = std::clamp(int(it.end * audio.rate), first, int(audio.pcm.size()));
                        if (first == last)
                            continue;
                        segment.pcm.assign(audio.pcm.begin() + first, audio.pcm.begin() + last);
                        segment.length = float(segment.pcm.size()) / segment.rate;
                        for (auto sample : segment.pcm)
                            segment.maximum = std::max(segment.maximum, std::abs(sample));
                        if (segment.maximum == 0)
                            continue;
                        float db = 20 * std::log10(segment.maximum);
                        if (step.label == "Loudness match")
                        {
                            segment.measure();
                            db = segment.integrated;
                        }
                        it.gain = std::clamp(v - db, gainFloorDb, gainCeilDb);
                    }
                    if (step.label == "Fades")
                    {
                        it.fadeIn = .002f;
                        it.fadeOut = v / 1000;
                    }
                    if (step.label == "High-pass")
                        it.highpass = v;
                    if (step.label == "Pitch random")
                        it.random = v;
                    if (step.label == "Rename" && !rename.empty())
                        it.name = rename + std::to_string(++num);
                }
            it.applied = complete;
            if (!complete)
                notice = "Some steps need decoded audio. Select the affected sound to decode it.";
        }
}
void batchOps()
{
    using namespace ImGui;
    int n = 0;
    for (auto &it : clips)
        n += it.chosen;
    ui::section_title("Batch operations", n);
    if (ui::primary_button("Apply", Icon::Check, {0, 0}, n > 0) && n)
        applyBatchSteps();
    RSR_TUT_CONTROL("reaudition.sound.batch.apply");
    next();
    if (ui::icon_button("undo", Icon::Refresh, "Undo"))
        restore();
    RSR_TUT_CONTROL("reaudition.sound.batch.undo");
    next();
    if (pick("Add step"))
        steps.push_back(steps[stepKind]);
    RSR_TUT_CONTROL("reaudition.sound.batch.add_step");
    if (pick(steps[stepKind].label.c_str(), false, -1))
        stepKind = (stepKind + 1) % 7;
    RSR_TUT_CONTROL("reaudition.sound.batch.kind");
    TextDisabled("WAV required for level analysis");

    for (int i = 0; i < int(steps.size()); i++)
    {
        auto &s = steps[i];
        PushID(i);
        Separator();
        checkItem(s.label.c_str(), s.enabled);
        RSR_TUT_CONTROL_N("reaudition.sound.batch.step.", s.label.c_str());
        SetItemTooltip("%s", s.key.c_str());
        if (s.label == "Rename")
        {
            SetNextItemWidth(-1);
            InputText("##rename", &rename);
        }
        else
            edit("Target", s.value, s.lo, s.hi);
        PopID();
    }
}
void batchControls()
{
    int chosen = int(std::count_if(clips.begin(), clips.end(), [](const Clip &it) { return it.chosen; }));
    if (pick((std::to_string(chosen) + " sounds selected").c_str(), chosen > 0))
        for (auto &it : clips)
            it.chosen = true;
    RSR_TUT_CONTROL("reaudition.sound.batch.count");
    ImGui::SetItemTooltip("Select all");
    next();
    toggle("Preview before and after", after);
    RSR_TUT_BOOL("reaudition.sound.batch.after", &after);
}
void batch()
{
    using namespace ImGui;
#include "reaudition_batch_peaks.inl"
    constexpr ImU32 trimColor = IM_COL32(226, 102, 92, 255);
    constexpr float headerHeight = 30, rowHeight = 36, waveHeight = 30;
    constexpr float exampleHeight = headerHeight + rowHeight * std::size(batchExamplePeaks);
    constexpr ImU32 panel = IM_COL32(17, 17, 19, 255);
    const bool example = !laneExample.sources.empty();
    const float width = GetContentRegionAvail().x;
    const float height = example ? std::min(GetContentRegionAvail().y, exampleHeight) : GetContentRegionAvail().y;
    auto corner = GetCursorScreenPos();
    RSR_TUT_TARGET_RECT("reaudition.sound.batch.table", corner, ImVec2(corner.x + width, corner.y + height));
    const bool interacting =
        IsMouseHoveringRect(corner, {corner.x + width, corner.y + height}) || IsMouseDown(ImGuiMouseButton_Left);
    const float scrollbar = interacting ? ImGui::GetStyle().ScrollbarSize : 0.f;
    const float padX = width > 1000 ? 12.f : 6.f;
    // Keep the 300 px trace independent of the width available for measurements.
    // The remaining columns follow the relative sizes of the reference table.
    const float waveWidth = std::clamp(width - 685.f, 190.f, 320.f);
    const float space = width - waveWidth;
    ui::push_font_mono();
    float lengthWidth = std::max(std::round(space * 188 / 854), CalcTextSize("0.00 s to 0.00 s").x + padX);
    float peakWidth = std::max(std::round(space * 198 / 854), CalcTextSize("-00.0 to -0.0 dBFS").x + 8);
    float loudnessWidth = std::max(std::round(space * 131 / 854), CalcTextSize("-00.0 LUFS").x + padX);
    ui::pop_font();
    float nameWidth = std::max(130.f, std::round(space * 209 / 854));
    ui::push_font_small();
    float statusWidth = std::max(space - nameWidth - lengthWidth - peakWidth - loudnessWidth - scrollbar,
                                 CalcTextSize("Applied").x + 32 + padX);
    ui::pop_font();
    GetWindowDrawList()->AddRectFilled(corner, {corner.x + width, corner.y + GetContentRegionAvail().y}, panel);
    PushStyleVar(ImGuiStyleVar_CellPadding, {0, 0});
    PushStyleVar(ImGuiStyleVar_ScrollbarSize, scrollbar);
    PushStyleColor(ImGuiCol_ScrollbarBg, panel);
    PushStyleColor(ImGuiCol_Text, ink);
    if (BeginTable("batch", 6,
                   ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit |
                       ImGuiTableFlags_NoPadOuterX,
                   {0, height}))
    {
        TableSetupColumn("Waveform, red is trimmed", ImGuiTableColumnFlags_WidthFixed, waveWidth);
        TableSetupColumn("Sound", ImGuiTableColumnFlags_WidthFixed, nameWidth);
        TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed, lengthWidth);
        TableSetupColumn("Peak", ImGuiTableColumnFlags_WidthFixed, peakWidth);
        TableSetupColumn("Loudness", ImGuiTableColumnFlags_WidthFixed, loudnessWidth);
        TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, statusWidth);
        TableSetupScrollFreeze(0, 1);
        TableNextRow(ImGuiTableRowFlags_None, headerHeight);
        TableSetBgColor(ImGuiTableBgTarget_RowBg0, panel);
        auto cell = [&]() {
            TableNextColumn();
            SetCursorPosX(GetCursorPosX() + padX);
            return GetCursorScreenPos();
        };
        ui::push_font_small();
        for (int j = 0; j < 6; ++j)
        {
            auto p = cell();
            labelAt(p, GetContentRegionAvail().x, headerHeight, TableGetColumnName(j), laneFaint);
            Dummy({1, headerHeight});
        }
        ui::pop_font();
        std::vector<float> peaks;
        std::vector<unsigned char> trace;
        ImGuiListClipper rows;
        rows.Begin(int(clips.size()), rowHeight);
        while (rows.Step())
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; i++)
            {
                PushID(i);
                // A background measurement must never change an authored clip boundary.
                auto it = clips[i];
                requestOverview(it.asset);
                if (auto found = native.overviews.find(it.asset); found != native.overviews.end() && it.end <= it.start)
                    it.end = found->second.seconds;
                TableNextRow(ImGuiTableRowFlags_None, rowHeight);
                auto p = cell();
                if (IsWindowHovered() && GetIO().MousePos.y >= p.y && GetIO().MousePos.y < p.y + rowHeight)
                    TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(34, 34, 38, 255));
                else if (it.chosen && i == clip)
                    TableSetBgColor(ImGuiTableBgTarget_RowBg0, tint(gold, .15f));
                float w = std::min(300.f, waveWidth - padX - 8);
                if (InvisibleButton("waveform", {w, rowHeight}))
                    clips[i].chosen = it.chosen = !it.chosen;
                SetItemTooltip("Include in batch");
                p.y += (rowHeight - waveHeight) * .5f;
                auto d = GetWindowDrawList();
                const auto &signal = after ? processed : audio;
                bool measuredRow =
                    !eventPreview && i == clip && !signal.pcm.empty() && (!after || readyKey == submitted);
                bool decoded = !audio.pcm.empty() && (native.decode ? it.asset == decodedId : it.file == projectFile);
                // Use the entire cached peak envelope for trim estimates. Resizing
                // the table must not change the projected duration.
                const bool exampleRow = example && !after && i < int(std::size(batchExamplePeaks));
                float first = 1, last = 0;
                float gain = linear(it.gain);
                float floor = linear(steps.front().value) * gain;
                auto cached = native.overviews.find(it.asset);
                bool full = cached != native.overviews.end() && it.start == 0 && it.slip == 0 &&
                            std::abs(it.end - cached->second.seconds) < .001f;
                int bins = full ? int(cached->second.peaks.size()) : 1024;
                float maximum = 0;
                if (!exampleRow)
                    peaks.assign(int(w), 0.f);
                for (int j = 0; j < bins; ++j)
                {
                    float t = float(j) / bins;
                    float v = after && measuredRow ? std::abs(signal.sample(t * signal.length))
                              : full               ? std::min(1.f, cached->second.peaks[j] * gain)
                                                   : amplitude(it, t, float(bins));
                    if (v >= floor)
                    {
                        first = std::min(first, t);
                        last = float(j + 1) / bins;
                    }
                    if (exampleRow)
                        continue;
                    maximum = std::max(maximum, v);
                    for (size_t x = j * peaks.size() / bins; x < ((j + 1) * peaks.size() + bins - 1) / bins; ++x)
                        peaks[x] = std::max(peaks[x], v);
                }
                ImU32 waveColor = tint(gold, it.chosen ? .8f : .35f);
                if (exampleRow)
                    laneEnvelope(p, w, waveHeight, waveColor, batchExamplePeaks[i],
                                 int(std::size(batchExamplePeaks[i])));
                else
                {
                    float scale = 255 * std::min(1.6f, .8f / std::max(.001f, maximum));
                    trace.resize(peaks.size());
                    std::transform(peaks.begin(), peaks.end(), trace.begin(), [scale](float v) {
                        return static_cast<unsigned char>(v > 0 ? std::max(1.f, std::round(v * scale)) : 0);
                    });
                    laneEnvelope(p, w, waveHeight, waveColor, trace.data(), int(trace.size()));
                }
                bool trimmed = steps.front().enabled && !after && last > first && (first > 0 || last < 1);
                if (trimmed)
                {
                    auto trim = [&](float t, float edge) {
                        float x = p.x + std::round(t * w);
                        d->AddRectFilled({std::min(x, edge), p.y}, {std::max(x, edge), p.y + waveHeight},
                                         tint(trimColor, .22f));
                        d->AddRectFilled({x - 1, p.y}, {x + 1, p.y + waveHeight}, tint(trimColor, .5f));
                    };
                    if (first > 0)
                        trim(first, p.x);
                    // The example marks the cut before rounding its duration to centiseconds.
                    if (last < 1)
                        trim(exampleRow ? .90f - .03f * (i % 5) : last, p.x + w);
                }
                auto namePos = cell();
                float nameSpace = std::max(1.f, GetContentRegionAvail().x);
                if (InvisibleButton("sound", {nameSpace, rowHeight}))
                {
                    clip = i;
                    eventPreview = false;
                    if (native.decode)
                        selectBankAudio(false);
                }
                labelAt(namePos, nameSpace, rowHeight, it.name, IsItemHovered() ? lightGold : it.chosen ? ink : muted);
                SetItemTooltip("%s", it.name.c_str());
                ui::push_font_mono();
                auto valueCell = [&]() {
                    cell();
                    SetCursorPosY(GetCursorPosY() + std::max(0.f, (rowHeight - GetFontSize()) * .5f));
                };
                valueCell();
                if (measuredRow && after)
                    Text("%.3f s", signal.length);
                else if (trimmed && it.end > it.start)
                {
                    Text("%.2f s to %.2f s", it.end - it.start, (it.end - it.start) * (last - first));
                    SetItemTooltip("Approximate trimmed length from the source peak envelope");
                }
                else if (it.end > it.start)
                    Text("%.3f s", it.end - it.start);
                else
                    TextDisabled("n/a");
                valueCell();
                float db = 0, lufs = 0;
                bool measuredClip = false;
                if (!after && native.overviews.contains(it.asset))
                {
                    const auto &overview = native.overviews.at(it.asset);
                    if (overview.maximum > 0 && it.start == 0 && std::abs(it.end - overview.seconds) < .001f)
                    {
                        db = 20 * std::log10(overview.maximum);
                        lufs = overview.integrated;
                        measuredClip = true;
                    }
                }
                else if (signal.maximum > 0 && ((after && measuredRow) || (!after && decoded && it.start == 0 &&
                                                                           std::abs(it.end - signal.length) < .001f)))
                {
                    db = 20 * std::log10(signal.maximum);
                    lufs = signal.integrated;
                    measuredClip = true;
                }
                if (measuredClip && !after && steps[1].enabled && it.chosen)
                {
                    Text("%.1f to %.1f dBFS", db, db + std::clamp(steps[1].value - db, gainFloorDb, gainCeilDb));
                    SetItemTooltip("Peak normalization preview, before other processing");
                }
                else if (measuredClip)
                    Text("%.1f dBFS", db);
                else
                    TextDisabled("n/a");
                valueCell();
                if (measuredClip)
                    Text("%.1f LUFS", lufs);
                else
                    TextDisabled("n/a");
                ui::pop_font();
                auto badgePos = cell();
                Dummy({1, rowHeight});
                badgePos.y += (rowHeight - 20) * .5f;
                ui::push_font_small();
                if (native.unavailable.contains(it.asset))
                    labelAt(badgePos, statusWidth - padX, 20, "No audio", muted);
                else if (native.decode && !native.overviews.contains(it.asset))
                    labelAt(badgePos, statusWidth - padX, 20, "Pending", muted);
                else
                {
                    const char *state = it.applied ? "Applied" : "Ready";
                    constexpr auto ok = IM_COL32(95, 176, 122, 255);
                    float labelWidth = CalcTextSize(state).x;
                    d->AddRectFilled(badgePos, {badgePos.x + std::max(63.f, 24 + labelWidth), badgePos.y + 20},
                                     IM_COL32(24, 24, 27, 255), 10);
                    d->AddLine({badgePos.x + 10, badgePos.y + 10}, {badgePos.x + 12, badgePos.y + 12}, ok);
                    d->AddLine({badgePos.x + 12, badgePos.y + 12}, {badgePos.x + 17, badgePos.y + 7}, ok);
                    labelAt({badgePos.x + 20, badgePos.y}, labelWidth, 20, state, ok);
                }
                ui::pop_font();
                PopID();
            }
        EndTable();
    }
    PopStyleColor(2);
    PopStyleVar(2);
}
std::vector<Action> &eventActions()
{
    auto &a = actions[selected];
    return a;
}
bool eventEditor = true;
String flowRoute(const Clip *sound) const
{
    if (sound)
    {
        auto found = sourceRoutes.find(sound->file.empty() ? sound->name : sound->file);
        if (found != sourceRoutes.end())
            return found->second;
    }
    return output;
}
void flowTools()
{
    using namespace ImGui;
    auto &a = eventActions();
    if (pick("Add action"))
    {
        selectFlow(FlowPart::Action);
        actionIndex = int(a.size());
        a.push_back({"Play", clips.empty() ? String{} : clips[clip].name});
    }
    next();
    if (pick("Remove") && a.size() > 1 && !a[std::clamp(actionIndex, 0, int(a.size()) - 1)].fromBank)
    {
        selectFlow(FlowPart::Action);
        a.erase(a.begin() + std::clamp(actionIndex, 0, int(a.size()) - 1));
        actionIndex = 0;
    }
    next();
    toggle("Matrix", matrix);
    RSR_TUT_TARGET("reaudition.mix.matrix");
    next();
    if (pick("Fit"))
        for (auto &it : a)
            it.x = it.y = 0;
    next();
    if (pick("Open in Sound"))
        tab = 1;
}
void flow(bool inlineTools)
{
    using namespace ImGui;
    auto &a = eventActions();
    syncFlow();
    if (!inlineTools)
        flowTools();
    if (matrix)
    {
        if (BeginTable("routes", 4, ImGuiTableFlags_Borders))
        {
            for (auto label : {"Action", "Source", "Pre-delay", "Value"})
                TableSetupColumn(label);
            TableHeadersRow();
            for (int i = 0; i < int(a.size()); i++)
            {
                auto &it = a[i];
                PushID(i);
                TableNextColumn();
                if (pick(it.kind.c_str(), i == actionIndex, -1))
                {
                    selectFlow(FlowPart::Action);
                    actionIndex = i;
                }
                TableNextColumn();
                TextUnformatted(it.target.c_str());
                TableNextColumn();
                if (!it.fromBank)
                    edit("ms", it.delay, 0, rsr::MilesBankProfile::delay_ms_max, "%.2f", 1);
                else if (it.hasDelay())
                    Text("%s ms", compact(it.delay).c_str());
                TableNextColumn();
                if (!it.fromBank)
                    edit("Value", it.value, 0, 1);
                else if (it.record->HasMember("value"))
                    nativeField("Value", (*it.record)["value"]);
                PopID();
            }
            EndTable();
        }
        return;
    }
    auto p = GetCursorScreenPos();
    float w = GetContentRegionAvail().x;
    auto d = GetWindowDrawList();
    // An explicit clip wins over a container name. Numbered takes under an
    // unresolved container target fan out independently to their output buses.
    struct Branch
    {
        int action;
        std::vector<int> outputs;
        const Clip *sound;
        const String *name;
    };
    std::vector<Branch> branches;
    std::vector<String> routes;
    std::vector<float> centers;
    std::vector<const Clip *> representatives;
    for (int i = 0; i < int(a.size()); ++i)
    {
        auto &it = a[i];
        auto routeIndex = [&](const String &key) {
            auto index = std::find(routes.begin(), routes.end(), key) - routes.begin();
            if (index == int(routes.size()))
                routes.push_back(key);
            return int(index);
        };
        auto append = [&](const Clip *sound) {
            branches.push_back({i, {routeIndex(flowRoute(sound))}, sound, nullptr});
        };
        auto first = branches.size();
        auto match = std::find_if(clips.begin(), clips.end(), [&](auto &v) { return v.name == it.target; });
        if (it.fromBank)
        {
            // Routes belong to the Play record, even when actions share a source.
            std::vector<int> outputs;
            for (auto &key : it.routes)
                outputs.push_back(routeIndex(key));
            for (auto &name : it.sounds)
                branches.push_back({i, outputs, nullptr, &name});
            if (it.sounds.empty())
                branches.push_back({i, {}, nullptr, nullptr});
        }
        else if (flowPage() && it.kind == "Play" && flowPools.contains(it.target))
        {
            for (int id : flowPools.at(it.target))
                append(&clips.at(id));
        }
        else if (match != clips.end())
            append(&*match);
        else
        {
            if (it.kind == "Play" && !it.target.empty())
            {
                String prefix = it.target + "_";
                for (auto &v : clips)
                    if (v.name.starts_with(prefix) && v.name.size() > prefix.size() &&
                        v.name.find_first_not_of("0123456789", prefix.size()) == String::npos)
                        append(&v);
            }
            if (branches.size() == first)
                append(nullptr);
        }
        centers.push_back((first + branches.size()) * .5f);
        representatives.push_back(branches[first].sound);
    }
    if (flowPage())
    {
        flowCanvas(branches, routes, representatives);
        return;
    }
    float available = GetContentRegionAvail().y;
    float pitch = 64;
    for (auto &item : a)
        if (!item.settings.empty())
            pitch = std::max(pitch, 40.f + 19 * item.settings.size());
    float height =
        std::max(72.f, std::max(float(branches.size()) * pitch + 10, available * (studioConsole ? .60f : .62f)));
    float step = (height - 10) / std::max(1, int(branches.size()));
    float center = p.y + height * .5f;
    d->AddRectFilled(p, {p.x + w, p.y + height}, dark);
    for (float y = p.y + 9; y < std::min(p.y + height, d->GetClipRectMax().y); y += 22)
        if (y >= d->GetClipRectMin().y)
            for (float x = p.x + 9; x < p.x + w; x += 22)
                d->AddRectFilled({x, y}, {x + 2, y + 2}, grid);
    auto cable = [&](float x, float y, float toX, float toY, ImU32 color) {
        float mid = (x + toX) * .5f;
        d->AddBezierCubic({x, y}, {mid, y}, {mid, toY}, {toX, toY}, color, 1.6f);
    };
    auto node = [&](const char *id, float x, float y, float size, const String &kind, const String &name, ImU32 color,
                    bool active = false, const Clip *sourceClip = nullptr, const Action *settings = nullptr) {
        float nodeHeight = settings           ? 32.f + 19 * settings->settings.size()
                           : sourceClip       ? std::min(78.f, step - 5)
                           : kind == "Bus"    ? std::min(92.f, height / routes.size() - 6)
                           : kind == "Output" ? std::min(114.f, height - 8)
                                              : 52.f;
        ImVec2 top{p.x + w * x, y - nodeHeight * .5f};
        float width = std::max(1.f, w * size);
        SetCursorScreenPos(top);
        InvisibleButton(id, {width, nodeHeight});
        bool clicked = IsItemClicked();
        auto end = GetItemRectMax();
        if (active)
            d->AddRect(top, end, tint(gold, .14f), 8, 0, 6);
        d->AddRectFilled(top, end, IsItemHovered() ? ui::tok().hover : IM_COL32(21, 21, 23, 255), 8);
        d->AddRect(top, end, active ? gold : IM_COL32(45, 45, 51, 255), 8);
        if (sourceClip)
            waveStrip(*sourceClip, {top.x + 10, top.y + 45}, width - 20, nodeHeight - 49);
        if (kind == "Output")
        {
            for (int ch = 0; ch < 2; ++ch)
                meterBar(top.x + 10 + 9 * ch, top.y + 49, nodeHeight - 56, meterLevel("", ch), 7);
        }
        if (kind == "Bus")
        {
            String key = name == "Master" ? "" : name;
            float level = std::max(meterLevel(key, 0), meterLevel(key, 1));
            float barWidth = std::max(1.f, width - 63);
            ImVec2 begin{top.x + 10, top.y + 49};
            d->AddRectFilled(begin, {begin.x + barWidth, begin.y + 4}, trackColor);
            d->AddRectFilled(begin, {begin.x + barWidth * std::clamp(level, 0.f, 1.f), begin.y + 4}, gold);
            labelAt({begin.x + barWidth + 4, begin.y - 8}, 42, 20,
                    level > 0 ? number(20 * std::log10(level), "%.1f") : "n/a", ink, 1);
            if (nodeHeight >= 80)
            {
                if (auto found = channels.find(key); found != channels.end())
                {
                    String effects;
                    for (auto &effect : found->second.current().fx)
                        effects += (effects.empty() ? "" : "    ") + effect.name;
                    labelAt({top.x + 12, top.y + 61}, width - 24, 21, effects, muted);
                }
            }
        }
        labelAt({top.x + 10, top.y + 3}, width - 16, 21, kind, active ? color : muted);
        if (settings)
            drawSettings(*settings, top, width);
        else
            labelAt({top.x + 10, top.y + 24}, width - 16, 21, name, ink);
        SetItemTooltip("%s   %s", kind.c_str(), name.c_str());
        return clicked;
    };
    float lastY = p.y + height;
    if (node("event", .016f, center, .13f, "Event", events.empty() ? audition() : events[selected], gold,
             flowSelection.part == FlowPart::Event))
    {
        selectFlow(FlowPart::Event);
        left = 1;
    }
    if (node("master", .89f, center, .104f, "Output", "Master", gold, flowSelection.part == FlowPart::Output))
    {
        selectFlow(FlowPart::Output);
        if (GetMouseClickedCount(0) == 2)
            tab = 3;
        busIndex = 0;
    }
    for (int i = 0; i < int(a.size()); ++i)
    {
        auto &it = a[i];
        PushID(i);
        float y = p.y + 5 + step * centers[i];
        float x = .212f + it.x / std::max(w, 1.f);
        float ay = y + it.y;
        auto color = i == actionIndex ? gold : tint(lightGold, .3f);
        const Clip *sample = representatives[i];
        cable(p.x + w * .146f, center, p.x + w * x, ay, color);
        lastY = std::max(lastY, ay + 28);
        if (node("action", x, ay, .19f,
                 "Action " + std::to_string(i + 1) +
                     (!it.settings.empty() ? "  " + it.kind
                      : it.delay > 0       ? "    pre-delay " + compact(it.delay) + " ms"
                                           : ""),
                 it.kind + "  " + it.target, gold, flowSelection.part == FlowPart::Action && i == actionIndex, sample,
                 it.settings.empty() ? nullptr : &it))
        {
            selectFlow(FlowPart::Action);
            actionIndex = i;
        }
        if (IsItemActive())
        {
            it.x = std::clamp(it.x + GetIO().MouseDelta.x, 0.f, w * .2f);
            it.y = std::max(-10.f, it.y + GetIO().MouseDelta.y);
        }
        PopID();
    }
    auto routeY = [&](int j) {
        return p.y + 5 + step * (float(branches.size()) * (j + .5f) / routes.size());
    };
    for (int j = 0; j < int(branches.size()); ++j)
    {
        PushID(j);
        auto &[i, outputs, sample, name] = branches[j];
        auto &it = a[i];
        float y = p.y + 5 + step * (j + .5f);
        auto color = i == actionIndex ? gold : tint(lightGold, .35f);
        cable(p.x + w * .402f + it.x, p.y + 5 + step * centers[i] + it.y, p.x + w * .478f, y, color);
        for (int route : outputs)
            cable(p.x + w * .668f, y, p.x + w * .727f, routeY(route), color);
        String caption = name ? *name : sample ? sample->name : it.target;
        if (sample && it.kind == "Play" && sample->name.starts_with(it.target + "_"))
        {
            auto split = it.target.find_last_of('_');
            if (split != String::npos)
                caption = sample->name.substr(split + 1);
        }
        if (node("target", .478f, y, .19f, it.kind == "Play" ? "Sound" : it.kind, caption, gold,
                 flowSelection.part == FlowPart::Target && flowSelection.index == j, sample,
                 it.settings.empty() ? nullptr : &it))
        {
            selectFlow(FlowPart::Target, j, sample ? sample->name : caption);
            actionIndex = i;
            if (sample)
            {
                clip = int(sample - clips.data());
                eventPreview = false;
                if (native.decode)
                    selectBankAudio(false);
                if (GetMouseClickedCount(0) == 2)
                    tab = 1;
            }
        }
        PopID();
    }
    for (int i = 0; i < int(routes.size()); ++i)
    {
        PushID(i);
        auto &route = routes[i];
        float y = routeY(i);
        cable(p.x + w * .857f, y, p.x + w * .89f, center, gold);
        if (node("bus", .727f, y, .13f, "Bus", route.empty() ? "Master" : route, green,
                 flowSelection.part == FlowPart::Bus && flowSelection.index == i))
        {
            selectFlow(FlowPart::Bus, i, route);
            for (int j = 0; j < int(buses.size()); ++j)
                if (buses[j].first == route)
                    busIndex = j;
            if (GetMouseClickedCount(0) == 2)
                tab = 3;
        }
        PopID();
    }
    SetCursorScreenPos({p.x, lastY + 4});
    Dummy({1, 1});
    if ((tab == 0 || studioConsole) && (!clips.empty() || localPreview()) && duration > 0)
    {
        if (tab == 0 && !eventPreview && !clips.empty() && eventEditor)
        {
            timeline();
            return;
        }
        auditionStrip(w, std::max(58.f, GetContentRegionAvail().y - 4));
    }
}
int auditionView = 2;
void auditionStrip(float w, float h)
{
    using namespace ImGui;
    const auto &sourceClip = previewClip();
    auto top = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    int metersShown = studioConsole && h > 90 && w > 700 ? std::min(3, int(buses.size())) : 0;
    float span = w - metersShown * 78;
    float waveWidth = !studioConsole && span > 550 && h > 90 ? std::floor(span * .54f) : span;
    SetCursorScreenPos({top.x, top.y + 25});
    if (InvisibleButton("preview", {std::max(1.f, w), std::max(1.f, h - 25)}) || IsItemActive())
        if (GetIO().MousePos.x < top.x + span)
            cursor =
                duration * std::clamp(GetIO().MousePos.x < top.x + waveWidth
                                          ? (GetIO().MousePos.x - top.x) / waveWidth
                                          : (GetIO().MousePos.x - top.x - waveWidth) / std::max(1.f, span - waveWidth),
                                      0.f, 1.f);
    if (IsItemDeactivated() && device.handle)
        startPreview(cursor);
    d->AddRectFilled(top, GetItemRectMax(), dark);
    d->AddLine(top, {top.x + w, top.y}, gold, 2);
    w = span;
    for (int i = 0; i < metersShown; ++i)
    {
        auto &key = buses[i].first;
        float x = top.x + w + i * 78;
        labelAt({x, top.y + 2}, 78, 22, key.empty() ? "Master" : key, muted, .5f);
        float level = std::max(meterLevel(key, 0), meterLevel(key, 1));
        for (int ch = 0; ch < 2; ++ch)
            meterBar(x + 29 + ch * 11, top.y + 27, h - 56, meterLevel(key, ch));
        labelAt({x, top.y + h - 26}, 78, 22, level > 0 ? number(20 * std::log10(level), "%.1f") : "n/a", muted, .5f);
    }
    auto bottom = GetCursorScreenPos();
    bool modes = studioConsole && w > 790 && h > 90;
    if (modes)
    {
        SetCursorScreenPos({top.x + w - 260, top.y + 2});
        int index = 0;
        PushID("preview mode");
        for (auto title : {"Wave", "Spectrum", "Both", "Voices"})
        {
            if (index)
                next();
            if (pick(title, auditionView == index, 0, Icon::None, 22))
                auditionView = index;
            ++index;
        }
        PopID();
        SetCursorScreenPos(bottom);
        Dummy({1, 0});
    }
    float header = w - (modes ? 260 : 0);
    labelAt({top.x + 8, top.y + 2}, header - 204, 22,
            sourceClip.name + "    " + compact(audio.rate / 1000.f) + " kHz    " +
                (audio.channels == 2   ? "stereo    "
                 : audio.channels == 1 ? "mono    "
                                       : "") +
                number(sourceClip.end - sourceClip.start, "%.2f s"),
            ink);
    labelAt({top.x + header - 190, top.y + 2}, 180, 22,
            "In " + number(markIn, "%.3f") + "    Out " + number(markOut, "%.3f"), muted, 1);
    bool split = waveWidth < span;
    int modeIndex = modes ? auditionView : 2;
    float spec = h > 90 && (modeIndex == 1 || modeIndex == 2) ? (h - 25) * (split || modeIndex == 1 ? 1.f : .50f) : 0;
    float waveHeight = h - 25 - (split ? 0 : spec);
    if (modeIndex == 3)
    {
        int count = 0;
        for (auto &it : clips)
            if (it.chosen && it.end > it.start)
                ++count;
        if (!count)
            labelAt({top.x + 8, top.y + 25}, w - 16, waveHeight, "No active voices", muted);
        float line = waveHeight / std::clamp(count, 1, 6);
        float y = top.y + 25;
        d->PushClipRect(top, {top.x + w, top.y + h}, true);
        for (auto &it : clips)
        {
            if (y + line > top.y + h + .1f)
                break;
            if (!it.chosen || it.end <= it.start)
                continue;
            float start = it.delay / duration;
            float spanTime = (it.end - it.start) * it.stretch / duration;
            if (spanTime > 0)
                for (int j = 0; j < int(w); ++j)
                {
                    float t = (j / w - start) / spanTime;
                    if (t < 0 || t > 1)
                        continue;
                    float r = amplitude(it, it.reverse ? 1 - t : t, w * spanTime) * line * .45f;
                    float mid = y + line * .5f;
                    d->AddRectFilled({top.x + j, mid - r}, {top.x + j + 1, mid + r}, bronze);
                }
            if (line > GetFontSize())
                labelAt({top.x + 6, y}, w - 12, line, it.name, ink);
            y += line;
        }
        d->PopClipRect();
    }
    else if (waveHeight > 0 && (audio.stereoPeaks.empty() ||
                                (native.decode ? sourceClip.asset != decodedId : sourceClip.file != projectFile)))
        waveStrip(sourceClip, {top.x, top.y + 25}, waveWidth, waveHeight);
    else if (waveHeight > 0)
    {
        float gain = linear(sourceClip.gain);
        for (int j = 0; j < int(waveWidth); ++j)
        {
            float t = sourceClip.reverse ? 1 - j / waveWidth : j / waveWidth;
            float time = sourceClip.start + sourceClip.slip + t * (sourceClip.end - sourceClip.start);
            if (time < 0 || time >= audio.length)
                continue;
            auto &values = audio.stereoPeaks[std::min(audio.stereoPeaks.size() - 1, size_t(time * audio.rate / 32))];
            for (int ch = 0; ch < 2; ++ch)
            {
                float mid = top.y + 25 + (.25f + ch * .5f) * waveHeight;
                float r = std::min(1.f, gain * values[ch]) * waveHeight * .245f;
                d->AddRectFilled({top.x + j, mid - r}, {top.x + j + 1, mid + r}, ch ? bronze : gold);
            }
        }
    }
    spectrumStrip(sourceClip, {top.x + (split ? waveWidth + 4 : 0), top.y + h - spec}, split ? span - waveWidth - 4 : w,
                  spec);
    playhead(top.x + waveWidth * cursor / duration, top.y + 23, top.y + h);
}
String parameter, target = "Route gain";
struct Mapping
{
    float low = 0, high = 1, smoothing = .1f, points[5] = {0, .2f, .4f, .8f, 1};
    int shape = 0;
};
std::map<String, Mapping> mappings;
void automation()
{
    using namespace ImGui;
    SetNextItemWidth(180);
    InputTextWithHint("##rtpc", "Game parameter", &parameter);
    RSR_TUT_STRING("reaudition.mix.parameter", &parameter);
    if (parameter.empty())
    {
        next();
        TextDisabled("Enter a game parameter to edit its curve");
        return;
    }
    if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
    {
        SetDragDropPayload("RVCTRL", parameter.c_str(), parameter.size() + 1);
        EndDragDropSource();
    }
    if (GetWindowWidth() > 955)
        next();
    for (auto label : {"Gain", "Pitch", "Send", "Route gain", "Distance"})
    {
        if (pick(label, target == label))
            target = label;
        if (target == label)
            RSR_TUT_TARGET("reaudition.mix.parameter_target");
        if (BeginDragDropTarget())
        {
            if (auto payload = AcceptDragDropPayload("RVCTRL"))
            {
                target = label;
                parameter = static_cast<const char *>(payload->Data);
            }
            EndDragDropTarget();
        }
        next();
    }
    if (GetWindowWidth() <= 955)
        NewLine();
    String prefix = levels()[busIndex].first + "/" + parameter + "/";
    auto &[low, high, smoothing, points, shape] = mappings[prefix + target];
    if (pick("Linear", shape == 0))
        shape = 0;
    next();
    if (pick("Smooth", shape == 1))
        shape = 1;
    RSR_TUT_TARGET("reaudition.mix.parameter_smooth");
    next();
    if (pick("Step", shape == 2))
        shape = 2;
    auto p = GetCursorScreenPos();
    bool wide = GetContentRegionAvail().x > 870;
    if (wide)
    {
        next();
        TextDisabled("Shift-drag drives the input while auditioning");
    }
    float w = std::max(1.f, GetContentRegionAvail().x - (wide ? 292 : 0));
    float graphH = std::max(160.f, GetContentRegionAvail().y - 5);
    float travel = graphH - 14;
    InvisibleButton("curve", {w, graphH});
    RSR_TUT_TARGET("reaudition.mix.parameter_curve");
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, GetItemRectMax(), dark);
    if (IsItemActive())
    {
        float t = std::clamp((GetIO().MousePos.x - p.x) / w, 0.f, 1.f);
        if (GetIO().KeyShift)
            live = t;
        else
            points[int(t * 4 + .5f)] = std::clamp(1 - (GetIO().MousePos.y - p.y - 7) / travel, 0.f, 1.f);
    }
    for (int i = 0; i <= 4; ++i)
    {
        float x = p.x + w * i / 4, y = p.y + i * graphH / 4;
        d->AddLine({x, p.y}, {x, p.y + graphH}, grid);
        d->AddLine({p.x, y}, {p.x + w, y}, grid);
        labelAt({x - 37 * (i / 4.f), p.y + graphH - 20}, 37, 19, number(i / 4.f), muted);
    }
    auto curveColor = [](const String &id) {
        if (id == "Route gain")
            return gold;
        if (id == "Pitch")
            return hue(3);
        if (id == "Distance")
            return green;
        return id == "Gain" ? hue(1) : blue;
    };
    for (auto &[key, line] : mappings)
    {
        if (!key.starts_with(prefix))
            continue;
        auto color = curveColor(key.substr(prefix.size()));
        ImVec2 prev{};
        for (int j = 0; j <= 120; ++j)
        {
            int i = std::min(j / 30, 3);
            float t = j / 30.f - i;
            if (line.shape == 1)
                t = t * t * (3 - 2 * t);
            if (line.shape == 2 && t < 1)
                t = 0;
            ImVec2 q = {p.x + w * j / 120, p.y + 7 + travel * (1 - std::lerp(line.points[i], line.points[i + 1], t))};
            if (j > 0)
            {
                if (color == blue)
                    d->AddQuadFilled(prev, q, {q.x, p.y + graphH}, {prev.x, p.y + graphH}, tint(color, .08f));
                if (color != gold || j % 2)
                    d->AddLine(prev, q, color, color == gold ? 1.5f : 2.f);
            }
            if (j % 30 == 0)
            {
                if (color == blue)
                {
                    d->AddRectFilled({q.x - 5, q.y - 5}, {q.x + 5, q.y + 5}, dark, 2);
                    d->AddRect({q.x - 5, q.y - 5}, {q.x + 5, q.y + 5}, color, 2, 0, 2);
                }
                else
                {
                    d->AddCircleFilled(q, 5, color);
                    d->AddCircle(q, 5, dark, 16, 2);
                }
            }
            prev = q;
        }
    }
    float liveX = p.x + w * live;
    d->AddLine({liveX, p.y}, {liveX, p.y + graphH}, tint(lightGold, .65f), 1.5f);
    labelAt({std::min(liveX + 6, p.x + w - 160), p.y + 2}, 160, 20, parameter + "  " + number(live) + "  live",
            lightGold);
    if (wide)
    {
        next();
        BeginGroup();
    }
    Text("%s %.2f live   %s", parameter.c_str(), live, levels()[busIndex].first.c_str());
    for (auto &[key, line] : mappings)
        if (key.starts_with(prefix))
        {
            auto id = key.substr(prefix.size());
            auto label = id == "Route gain" ? String("Main route gain")
                         : id == "Send"
                             ? "Send gain to " + (channel().target.empty() ? String("Master") : channel().target)
                             : id;
            TextColored(ColorConvertU32ToFloat4(curveColor(id)), "%s", label.c_str());
        }
    edit("Input min", low, -100, 100);
    edit("Input max", high, 0, 100);
    edit("Smoothing", smoothing, 0, 1);
    if (wide)
        EndGroup();
}
void sendMix()
{
    if (events.empty() || eventsDecoded())
        return;
    bool solo = false;
    for (auto &[key, v] : buses)
        if (!key.empty() && channels[key].solo)
            solo = true;
    for (auto &[key, v] : buses)
    {
        auto &c = channels[key];
        service().send("gain", {}, key, c.mute || (solo && !key.empty() && !c.solo) ? -96 : v);
    }
}
bool shelf = false, liveMode = false;
float room = 0;
void meters()
{
    using namespace ImGui;
    if (peak > 0)
        Text("Master peak   %.1f dB", 20 * std::log10(peak));
    else
        TextDisabled("Master peak   n/a");
    ui::progress_bar(peak, 0, ui::Tone::Warn);
    PlotLines("##history", history, 160, tick, "Level history", 0, 1, {-1, expanded ? 120.f : 54.f});
    float maximum = *std::max_element(history, history + 160);
    if (maximum > 0)
        Text("Peak hold   %.1f dB", 20 * std::log10(maximum));
    const auto &signal = processed.pcm.empty() ? audio : processed;
    if (signal.shortTerm.empty())
        TextWrapped("Short / Integrated LUFS   n/a");
    else
    {
        size_t frame = std::min(signal.shortTerm.size() - 1, size_t(std::max(cursor, 0.f) * 10));
        TextDisabled("WAV estimates   Mono");
        Text("Short %.1f LUFS", signal.shortTerm[frame]);
        Text("Integrated %.1f LUFS", signal.integrated);
        Text("True peak %.1f dBTP", 20 * std::log10(std::max(.000016f, signal.interpolatedPeak)));
        if (expanded)
            PlotLines("##loudness", signal.shortTerm.data(), int(signal.shortTerm.size()), 0, "Loudness history", -70,
                      0, {-1, 60});
    }
}
bool mixTree = false, mixDetails = false, mixCards = false;
bool studioConsole = false, consoleOnly = false;
void consoleStrips(float width, bool sideRack, bool compactConsole)
{
    using namespace ImGui;
    BeginChild("console",
               {sideRack ? std::min(std::floor(width * (consoleOnly ? .44f
                                                        : lanes     ? .38f
                                                                    : .74f)),
                                    std::max(124.f, levels().size() * 110.f))
                         : 0,
                compactConsole ? 150.f : 0.f},
               0, ImGuiWindowFlags_HorizontalScrollbar);
    auto d = GetWindowDrawList();
    bool inserts = mix && consoleOnly && !compactConsole && GetContentRegionAvail().y > 340;
    bool trimControls = !compactConsole || mix;
    float h = std::max(40.f, GetContentRegionAvail().y - (trimControls ? 118 : 90) - (inserts ? 122 : 0));
    int visibleCount = std::max(1, std::min(int(levels().size()), int(GetContentRegionAvail().x / 82)));
    float stride = std::min(130.f, std::floor((GetContentRegionAvail().x + 5) / visibleCount));
    float strip = stride - 5;
    float scroll = GetScrollX(), visible = GetWindowWidth();
    for (int i = 0; i < int(levels().size()); i++)
    {
        auto &[key, gain] = levels()[i];
        if (stride * (i + 1) < scroll || stride * i > scroll + visible)
        {
            if (i)
                next();
            Dummy({strip, h + 110});
            continue;
        }
        auto &c = channels[key];
        PushID(i);
        if (i)
            next();
        BeginGroup();
        auto top = GetCursorScreenPos();
        d->AddLine({top.x + strip + 2, top.y}, {top.x + strip + 2, top.y + h + 118}, grid);
        if (i == busIndex)
            d->AddRectFilled(top, {top.x + strip, top.y + GetContentRegionAvail().y}, tint(gold, .075f));
        if (pick(key.empty() ? "Master" : key.c_str(), i == busIndex, strip))
            busIndex = i;
        if (inserts)
        {
            String route = key.empty() ? "Output" : c.target.empty() ? "Master" : "Send " + c.target;
            if (pick(route.c_str(), false, strip, Icon::ChevronDown, 21))
                OpenPopup("routing");
            if (BeginPopup("routing"))
            {
                if (!key.empty())
                    InputText("Send", &c.target);
                edit("Route gain", c.route, gainFloorDb, gainCeilDb, "%.1f dB");
                EndPopup();
            }
            auto &fx = c.current().fx;
            for (int j = 0; j < 3; ++j)
            {
                PushID(j);
                if (j < int(fx.size()))
                {
                    if (pick(fx[j].name.c_str(), false, strip, Icon::None, 22))
                    {
                        busIndex = i;
                        c.slot = j;
                    }
                }
                else
                    Dummy({strip, 22});
                PopID();
            }
            if (pick("Add FX", false, strip, Icon::Plus, 22))
            {
                busIndex = i;
                sheet = true;
                mix = false;
                tab = 3;
            }
        }
        float controlWidth = std::min(strip - 28, 38.f);
        SetCursorPosX(GetCursorPosX() + (strip - controlWidth - 25) * .5f);
        if (fader(gain, gainFloorDb, key.empty() ? 0.f : gainCeilDb, controlWidth, h, gold))
        {
            busIndex = i;
            sendMix();
        }
        next();
        auto meter = GetCursorScreenPos();
        for (int ch = 0; ch < 2; ch++)
        {
            float v = meterLevel(key, ch);
            float x = meter.x + ch * 9;
            meterBar(x, meter.y, h, v, 7);
        }
        Dummy({20, h});
        ui::push_font_mono();
        labelAt(GetCursorScreenPos(), strip, 18, number(gain, "%+.1f"), i == busIndex ? lightGold : ink, .5f);
        ui::pop_font();
        Dummy({strip, 18});
        if (pick("M", c.mute, (strip - 5) / 2))
        {
            c.mute = !c.mute;
            sendMix();
        }
        next();
        if (pick("S", c.solo, (strip - 5) / 2))
        {
            c.solo = !c.solo;
            sendMix();
        }
        if (trimControls)
        {
            if (ui::icon_button("sendpan", Icon::Sliders, "Send and pan"))
                OpenPopup("trim");
            if (BeginPopup("trim"))
            {
                SetNextItemWidth(138);
                DragFloat("Send", &c.send, .25f, gainFloorDb, gainCeilDb, "%.1f");
                SetNextItemWidth(138);
                DragFloat("Pan", &c.pan, .01f, -1, 1, "%.2f");
                EndPopup();
            }
            next();
            if (pick("DSP", false, strip - 31))
            {
                busIndex = i;
                mix = false;
                tab = 3;
            }
        }
        EndGroup();
        PopID();
    }
    EndChild();
}
#include "reaudition_mixer.inl"
