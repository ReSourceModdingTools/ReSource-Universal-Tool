// Event-lane drawing. Distances are in seconds until transformed by the ruler.
std::array<float, 2> laneRazor{};
float laneSplitHover = 0, laneDragCursor = -1;
static void laneBolt(ImDrawList *d, ImVec2 p, ImU32 color)
{
    const ImVec2 points[] = {{p.x + 1, p.y - 5.5f}, {p.x - 4, p.y + 1}, {p.x, p.y + 1},
                             {p.x - 1, p.y + 5.5f}, {p.x + 4, p.y - 1}, {p.x, p.y - 1}};
    d->AddPolyline(points, 6, color, ImDrawFlags_Closed, 1.1f);
}
static void laneIcon(ImDrawList *d, Icon icon, ImVec2 p, ImU32 color)
{
    auto line = [&](float x, float y, float x2, float y2) {
        d->AddLine({p.x + x, p.y + y}, {p.x + x2, p.y + y2}, color, 1.2f);
    };
    if (icon == Icon::Wave)
    {
        const ImVec2 points[] = {{p.x - 6, p.y},     {p.x - 4, p.y}, {p.x - 3, p.y - 3.5f}, {p.x, p.y + 3.5f},
                                 {p.x + 2, p.y - 5}, {p.x + 4, p.y}, {p.x + 6, p.y}};
        d->AddPolyline(points, 7, color, 0, 1.1f);
    }
    else if (icon == Icon::Play)
        laneBolt(d, p, color);
    else if (icon == Icon::Sequence)
    {
        d->AddRect({p.x - 5, p.y - 5}, {p.x + 5, p.y + 5}, color, 2);
        for (float j : {-2.f, 0.f, 2.f})
            d->AddCircleFilled({p.x + j, p.y + j}, .9f, color);
    }
    else if (icon == Icon::List)
    {
        for (float j : {-5.f, -1.f, 3.f})
            d->AddRect({p.x + j, p.y - 3}, {p.x + j + 3, p.y + 4}, color);
    }
    else if (icon == Icon::Graph)
    {
        line(-5, 0, -2, 0);
        for (float y : {-3.5f, 3.5f})
        {
            line(-2, 0, 2, y);
            line(2, y, 5, y);
        }
    }
    else if (icon == Icon::Project)
    {
        d->AddRect({p.x - 5, p.y - 3}, {p.x + 5, p.y + 5}, color, 1);
        line(-5, 0, 5, 0);
        line(-2, -3, -2, -5);
        line(-2, -5, 2, -5);
        line(2, -5, 2, -3);
    }
    else if (icon == Icon::Sliders)
    {
        for (int j = 0; j < 3; ++j)
        {
            float x = 4.f * (j - 1), y = j == 0 ? 1.f : j == 1 ? -1.f : 3.f;
            line(x, -5.f + 1.5f * j, x, 5);
            line(x - 1, y, x + 1, y);
        }
    }
    else
        ui::draw_icon(d, icon, p, 14, color);
}
std::vector<std::pair<float, String>> laneMarkers;
static constexpr ImU32 laneFaint = IM_COL32(95, 91, 83, 255), laneRed = IM_COL32(226, 102, 92, 255);
static constexpr ImU32 laneBlue = IM_COL32(111, 180, 220, 255);
static void laneFade(ImDrawList *d, float x, float handle, float top, float bottom, bool out, int shape, bool example)
{
    // Use the fixture's quadratic handles for the illustration. In the editor
    // the gain at each point follows the selected audio fade law.
    float h = bottom - top, w = std::abs(handle - x);
    float bend = out != (shape == 2) ? .85f : .15f;
    float dx = out ? -1.f : 1.f;
    float edge = x + dx;
    ImVec2 low{edge, bottom + 1}, high{handle + dx, top + 1};
    ImVec2 control{edge + dx * std::round(w * .2f), top + 1 + h * bend};
    ImVec2 points[33];
    auto flags = d->Flags;
    d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    d->PushClipRect({std::min(x, handle), top + 1}, {std::max(x, handle), bottom - 1}, true);
    for (int j = 0; j <= 32; ++j)
    {
        float t = j / 32.f, u = 1 - t;
        points[j] = {u * u * low.x + 2 * u * t * control.x + t * t * high.x,
                     u * u * low.y + 2 * u * t * control.y + t * t * high.y};
        if (!example)
        {
            float gain = Clip::fadeGain(shape, t);
            points[j] = {std::lerp(low.x, high.x, t), std::lerp(low.y, high.y, gain)};
        }
        if (j)
            d->AddQuadFilled(points[j - 1], points[j], {points[j].x, top}, {points[j - 1].x, top},
                             IM_COL32(0, 0, 0, 115));
    }
    d->Flags = flags;
    d->AddPolyline(points, 33, lightGold, 0, 1.6f);
    d->PopClipRect();
    d->AddCircleFilled({handle + dx, top + 5}, 5, lightGold);
}
static void laneTag(ImVec2 p, float right, const String &text, ImU32 border = IM_COL32(44, 44, 49, 255))
{
    using namespace ImGui;
    ui::push_font_small();
    float width = std::min(right - p.x, CalcTextSize(text.c_str()).x + 16);
    if (width > 30)
    {
        auto d = GetWindowDrawList();
        d->AddRectFilled(p, {p.x + width, p.y + 23}, IM_COL32(11, 11, 12, 242), 5);
        d->AddRect(p, {p.x + width, p.y + 23}, border, 5);
        labelAt({p.x + 8, p.y}, width - 16, 23, text, ink);
    }
    ui::pop_font();
}
static void laneRoutingIcon(ImDrawList *d, ImVec2 p, ImU32 color)
{
    for (float dy : {-4.f, 4.f})
    {
        d->AddCircle({p.x - 5, p.y + dy}, 1.6f, color, 0, 1.3f);
        d->AddLine({p.x - 3, p.y + dy}, {p.x - .5f, p.y + dy}, color, 1.3f);
        d->AddLine({p.x - .5f, p.y + dy}, {p.x + 2.5f, p.y}, color, 1.3f);
    }
    d->AddCircle({p.x + 5, p.y}, 1.6f, color, 0, 1.3f);
}
static void laneCurveIcon(ImDrawList *d, ImVec2 p, ImU32 color)
{
    d->AddLine({p.x - 6, p.y - 6}, {p.x - 6, p.y + 6}, tint(color, .6f));
    d->AddLine({p.x - 6, p.y + 6}, {p.x + 6, p.y + 6}, tint(color, .6f));
    d->AddBezierCubic({p.x - 6, p.y + 6}, {p.x - 2, p.y + 6}, {p.x + 1, p.y - 6}, {p.x + 6, p.y - 6}, color, 1.3f);
}
static void laneMeter(float x, float y, float height, float level, float hold)
{
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled({x, y}, {x + 5, y + height}, IM_COL32(27, 27, 30, 255), 2);
    auto Y = [&](float t) {
        return y + height * (1 - std::clamp(t, 0.f, 1.f));
    };
    if (level > 0)
    {
        d->PushClipRect({x, std::ceil(Y(level))}, {x + 5, y + height}, true);
        auto section = [&](float from, float to, ImU32 low, ImU32 high) {
            d->AddRectFilledMultiColor({x, Y(to)}, {x + 5, Y(from)}, high, high, low, low);
        };
        section(0, .60f, bronze, gold);
        section(.60f, .85f, gold, lightGold);
        section(.85f, 1, lightGold, red);
        d->PopClipRect();
    }
    if (hold > 0)
        d->AddRectFilled({x, std::ceil(Y(hold)) - 2}, {x + 5, std::ceil(Y(hold))}, lightGold);
}
// Integrate each column across the linear peak envelope. A fractional pixel
// at either edge keeps quiet tails visible without inflating them to a solid line.
static void laneEnvelope(ImVec2 p, float w, float h, ImU32 color, const unsigned char *peaks, int count)
{
    auto d = ImGui::GetWindowDrawList();
    if (w <= 0 || h <= 0 || count < 2)
        return;
    float mid = p.y + .5f * h;
    int first = int(std::max(std::ceil(p.x), d->GetClipRectMin().x));
    int end = int(std::min(std::ceil(p.x + w), d->GetClipRectMax().x));
    for (int i = first; i < end; ++i)
    {
        float x = float(i);
        auto radius = [&](float offset) {
            float u = std::clamp((x - p.x + offset) / w, 0.f, 1.f) * (count - 1);
            int k = std::min(int(u), count - 2);
            return std::lerp(float(peaks[k]), float(peaks[k + 1]), u - k) * (h / 510.f);
        };
        float a = radius(0), b = radius(1);
        float inner = std::floor(std::min(a, b)), outer = std::ceil(std::max(a, b));
        if (inner > 0)
            d->AddRectFilled({x, mid - inner}, {x + 1, mid + inner}, color);
        for (float j = inner; j < outer; ++j)
        {
            float alpha = 0;
            for (int k = 0; k < 8; ++k)
                alpha += std::clamp(std::lerp(a, b, (k + .5f) / 8) - j, 0.f, 1.f);
            ImU32 fill =
                (color & ~IM_COL32_A_MASK) | (ImU32((color >> IM_COL32_A_SHIFT) * alpha / 8 + .5f) << IM_COL32_A_SHIFT);
            d->AddRectFilled({x, mid - j - 1}, {x + 1, mid - j}, fill);
            d->AddRectFilled({x, mid + j}, {x + 1, mid + j + 1}, fill);
        }
    }
}
enum class LaneWave
{
    Core,
    Overlap,
    Take1,
    Take2,
    Take3,
    Take4,
    Tail,
    Mech,
    Drag,
    PlayCore,
    PlayTail,
    PlayMech,
    Preview
};
static void laneExampleWave(LaneWave wave, ImVec2 p, float width, float height, ImU32 color)
{
#include "reaudition_lane_peaks.inl"
    struct Peaks
    {
        const unsigned char *data;
        int count;
    };
    static constexpr Peaks traces[] = {
        {exampleCore, int(std::size(exampleCore))},         {exampleOverlap, int(std::size(exampleOverlap))},
        {exampleTake1, int(std::size(exampleTake1))},       {exampleTake2, int(std::size(exampleTake2))},
        {exampleTake3, int(std::size(exampleTake3))},       {exampleTake4, int(std::size(exampleTake4))},
        {exampleTail, int(std::size(exampleTail))},         {exampleMech, int(std::size(exampleMech))},
        {exampleDrag, int(std::size(exampleDrag))},         {examplePlayCore, int(std::size(examplePlayCore))},
        {examplePlayTail, int(std::size(examplePlayTail))}, {examplePlayMech, int(std::size(examplePlayMech))},
        {examplePreview, int(std::size(examplePreview))},
    };
    const auto &trace = traces[int(wave)];
    laneEnvelope(p, width, height, color, trace.data, trace.count);
}
void laneTrace(const Clip &it, ImVec2 p, float width, float height, ImU32 color, float step = 2.f) const
{
    if (width <= 0 || height <= 0)
        return;
    auto d = ImGui::GetWindowDrawList();
    // Event clips display the source waveform. The gain line shows the applied level.
    auto trace = it;
    trace.gain = 0;
    const float mid = p.y + height * .5f;
    float start = std::max(0.f, d->GetClipRectMin().x - p.x - step);
    float end = std::min(width, d->GetClipRectMax().x - p.x + step);
    if (end < start)
        return;
    auto flags = d->Flags;
    d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    float last = 0;
    for (float j = start; j < end + step; j += step)
    {
        float t = std::min(j / width, 1.f);
        float radius = amplitude(trace, it.reverse ? 1 - t : t, width) * height * .5f;
        if (j > start && (radius > 0 || last > 0))
        {
            float x = p.x + j;
            float strength = std::min(1.f, last + radius);
            ImU32 fill =
                (color & ~IM_COL32_A_MASK) | (ImU32((color >> IM_COL32_A_SHIFT) * strength) << IM_COL32_A_SHIFT);
            float a = std::max(.51f, last), b = std::max(.51f, radius);
            d->AddQuadFilled({x - step, mid - a}, {x, mid - b}, {x, mid + b}, {x - step, mid + a}, fill);
        }
        last = radius;
    }
    d->Flags = flags;
}
void laneLabel(ImVec2 p, float w, float h, int index, const String &title, const String &subtitle, bool console)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    PushID(title.c_str());
    auto &sound = clips[index];
    d->AddLine({p.x + w - 1, p.y}, {p.x + w - 1, p.y + h}, grid);
    float y = p.y + std::floor(h * .5f) - (console ? 20.f : 34.f);
    SetCursorScreenPos({p.x + 12, y});
    if (InvisibleButton(title.c_str(), {w - 20, 40}))
    {
        clip = index;
        eventPreview = false;
        if (native.decode)
            selectBankAudio(true);
        else
            play();
    }
    RSR_TUT_CONTROL_N("reaudition.sound.lane.play.", sound.name.c_str());
    SetItemTooltip("Play %s", sound.name.c_str());
    float px = p.x + (console ? 20 : 18);
    d->AddTriangle({px, y + 5}, {px + 7, y + 10}, {px, y + 14},
                   IsItemHovered()            ? lightGold
                   : console && index != clip ? muted
                                              : gold,
                   1.2f);
    labelAt({p.x + (console ? 38 : 35), y}, w - 38, 20, title, ink);
    ui::push_font_small();
    labelAt({p.x + (console ? 16 : 14), y + 20}, w - 16, 20, subtitle, console ? muted : laneFaint);
    ui::pop_font();
    if (console)
    {
        PopID();
        return;
    }
    const auto found = sourceRoutes.find(sound.file.empty() ? sound.name : sound.file);
    String route = found != sourceRoutes.end() ? found->second : String{};
    auto &bus = channels[route];
    SetCursorScreenPos({p.x + 14, y + 48});
    if (laneChip("M", bus.mute))
    {
        bus.mute = !bus.mute;
        sendMix();
    }
    RSR_TUT_TARGET("reaudition.sound.lane.mute");
    SetItemTooltip("Mute %s", route.empty() ? "Master" : route.c_str());
    next();
    if (laneChip("S", bus.solo))
    {
        bus.solo = !bus.solo;
        if (bus.solo)
            bus.mute = false;
        sendMix();
    }
    RSR_TUT_TARGET("reaudition.sound.lane.solo");
    SetItemTooltip("Solo %s", route.empty() ? "Master" : route.c_str());
    PopID();
}
static bool laneApply()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    bool pressed = InvisibleButton("Apply", {78, 28});
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, GetItemRectMax(), IsItemHovered() ? lightGold : gold, 5);
    laneIcon(d, Icon::Check, {p.x + 19, p.y + 14}, dark);
    labelAt({p.x + 31, p.y}, 46, 28, "Apply", dark);
    return pressed;
}
static void laneSplitDial(ImVec2 center, const char *title, float &value, float low, float high, float reference,
                          float fraction, const char *unit)
{
    using namespace ImGui;
    PushID(title);
    SetCursorScreenPos({center.x - 32, center.y - 17});
    InvisibleButton("dial", {64, 67});
    if (IsItemActive() && IsMouseDragging(0, 0))
        value = std::clamp(value - GetIO().MouseDelta.y * (high - low) * (GetIO().KeyShift ? .001f : .006f), low, high);
    if (IsItemHovered())
    {
        SetTooltip("%s   %.2f %s", title, value, unit);
        if (IsMouseDoubleClicked(0))
            OpenPopup("value");
    }
    valuePopup(title, value, low, high);
    // Preserve the full drag range while giving the usual editing range more travel.
    float u = value < reference ? fraction * (value - low) / (reference - low)
                                : fraction + (1 - fraction) * (value - reference) / (high - reference);
    float start = 2.3561945f, angle = start + 4.712389f * u;
    auto d = GetWindowDrawList();
    auto point = [&](float t, float radius) {
        return ImVec2{center.x + std::cos(t) * radius, center.y + std::sin(t) * radius};
    };
    auto arc = [&](float end, ImU32 color) {
        d->PathArcTo(center, 13, start, end, 32);
        d->PathStroke(color, 0, 4);
        d->AddCircleFilled(point(start, 13), 2, color);
        d->AddCircleFilled(point(end, 13), 2, color);
    };
    arc(start + 4.712389f, IM_COL32(38, 38, 43, 255));
    arc(angle, laneBlue);
    d->AddCircleFilled(center, 7, IM_COL32(27, 27, 31, 255));
    d->AddLine(center, point(angle, 6), ink, 2);
    ui::push_font_small();
    labelAt({center.x - 34, center.y + 17}, 68, 17, compact(value) + " " + unit, ink, .5f);
    labelAt({center.x - 39, center.y + 34}, 78, 17, title, muted, .5f);
    ui::pop_font();
    PopID();
}
void laneSplitTools(size_t count)
{
    using namespace ImGui;
    auto pos = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    ui::draw_icon(d, Icon::Maximize, {pos.x + 24, pos.y + 39}, 15, laneBlue);
    labelAt({pos.x + 38, pos.y + 29}, 96, 20, "Dynamic split", ink);
    ui::push_font_small();
    labelAt({pos.x + 16, pos.y + 49}, 116, 18, std::to_string(count) + " splits previewed", laneFaint);
    ui::pop_font();
    laneSplitDial({pos.x + 310, pos.y + 31}, "Threshold", threshold, -96, 0, -24, .55f, "dB");
    laneSplitDial({pos.x + 383, pos.y + 31}, "Min length", minLength, 10, 500, 80, .30f, "ms");
    laneSplitDial({pos.x + 445, pos.y + 31}, "Pad", pad, 0, 100, 5, .20f, "ms");
    SetCursorScreenPos({pos.x + 134, pos.y + 37});
    const char *methods[] = {"Transients", "Silence"};
    int method = transient ? 0 : 1;
    if (ui::segmented("method", &method, methods, 2))
        transient = method == 0;
    SetCursorScreenPos({pos.x + 470, pos.y + 37});
    auto option = [&](const char *name, bool on) {
        auto p = GetCursorScreenPos();
        float w = CalcTextSize(name).x + 18;
        bool pressed = InvisibleButton(name, {w, 22});
        d->AddRectFilled(p, GetItemRectMax(), on ? gold : IsItemHovered() ? ui::tok().hover : dark, 4);
        labelAt(p, w, 22, name, on ? dark : muted, .5f);
        next();
        return pressed;
    };
    if (option("Split", !removeQuiet && !newSounds))
        removeQuiet = newSounds = false;
    if (option("Remove silence", removeQuiet))
        removeQuiet = !removeQuiet;
    if (option("New sounds", newSounds))
        newSounds = !newSounds;
    SetCursorScreenPos({pos.x, pos.y + 95});
    auto hint = GetCursorScreenPos();
    float width = GetContentRegionAvail().x;
    d->AddLine(hint, {hint.x + width, hint.y}, grid);
    float x = hint.x + 16;
    ui::push_font_small();
    for (auto [key, label] : {std::pair{"Edge", "Trim"},
                              {"Corner", "Fade"},
                              {"Top", "Volume"},
                              {"Alt+drag", "Slip"},
                              {"Ctrl+drag", "Copy"},
                              {"S", "Split"},
                              {"R", "Reverse"},
                              {"Shift+drag playhead", "Scrub"}})
    {
        float keyWidth = CalcTextSize(key).x + 10, textWidth = CalcTextSize(label).x;
        if (x + keyWidth + 5 + textWidth > hint.x + width)
            break;
        d->AddRect({x, hint.y + 10}, {x + keyWidth, hint.y + 30}, grid, 3);
        labelAt({x, hint.y}, keyWidth, 40, key, ink, .5f);
        labelAt({x + keyWidth + 5, hint.y}, textWidth, 40, label, muted);
        x += keyWidth + textWidth + 21;
    }
    ui::pop_font();
    Dummy({width, 40});
    SetCursorScreenPos({pos.x + width - 94, pos.y + 34});
}
void lanePreview(float w, float h)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    auto sound = previewClip();
    if (auto info = native.overviews.find(sound.asset); info != native.overviews.end())
    {
        sound.start = 0;
        sound.end = info->second.seconds;
    }
    float seconds = std::max(.001f, sound.end - sound.start);
    d->AddLine(p, {p.x + w, p.y}, grid);
    laneIcon(d, Icon::Wave, {p.x + 22, p.y + 17}, gold);
    labelAt({p.x + 41, p.y}, w - 292, 34, sound.name, ink);
    float titleWidth = CalcTextSize(sound.name.c_str()).x;
    labelAt({p.x + 51 + titleWidth, p.y}, w - 300 - titleWidth, 34, number(seconds, "%.2f s"), muted);
    SetCursorScreenPos({p.x + w - 90 - CalcTextSize("In 0.000Out 0.000").x, p.y + 7});
    if (laneChip("In " + number(markIn, "%.3f")))
        cursor = markIn;
    next();
    if (laneChip("Out " + number(markOut, "%.3f")))
        cursor = markOut;
    SetCursorScreenPos({p.x + w - 42, p.y + 4});
    if (ui::icon_button("open sound", Icon::Maximize, "Open in Sound tab"))
        tab = 1;
    SetCursorScreenPos({p.x, p.y + 35});
    if (InvisibleButton("preview", {w, h - 35}) || IsItemActive())
        cursor = std::clamp((GetIO().MousePos.x - p.x) / w, 0.f, 1.f) * duration;
    if (IsItemDeactivated() && device.handle)
        startPreview(cursor);
    p.y += 35;
    h -= 35;
    d->AddRectFilled(p, GetItemRectMax(), IM_COL32(14, 14, 16, 255));
    bool example = !laneExample.sources.empty();
    if (example)
        laneExampleWave(LaneWave::Preview, p, w - 1, h, tint(gold, .85f));
    else
        laneTrace(sound, p, w, h, tint(gold, .85f));
    for (float edge : {markIn, markOut})
    {
        float t = example ? (edge == markIn ? .06f : .84f) : std::clamp(edge / seconds, 0.f, 1.f);
        float x = p.x + std::round(w * t);
        d->AddRectFilled({edge == markIn ? p.x : x, p.y}, {edge == markIn ? x : p.x + w, p.y + h},
                         IM_COL32(0, 0, 0, 115));
    }
    float head = p.x + std::round((w - 1) * std::clamp(cursor / duration, 0.f, 1.f));
    d->AddLine({head, p.y}, {head, p.y + h}, IM_COL32(255, 244, 207, 255), 2);
}
