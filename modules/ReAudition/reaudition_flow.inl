// The signal-flow workspace and the Studio Flow tab share a routing canvas.
// Other Studio pages continue to use their inline graph and audition strip.
#include "reaudition_flow_example.inl"
bool flowPage() const
{
    return !mix && ((!studioConsole && tab == 0 && !eventEditor) || (studioConsole && tab == 2));
}
bool flowFocus = false, flowPreviewFocus = false, flowAudioTab = false;
static String flowSoundName(const String &name)
{
    auto last = name.rfind('_');
    auto prev = last == String::npos || !last ? String::npos : name.rfind('_', last - 1);
    return prev == String::npos ? name : name.substr(prev + 1);
}
// Allow native wheel scrolling at all times. Reveal a draggable scrollbar
// as the pointer approaches the edge, including while dragging the thumb.
static ImGuiWindowFlags flowScrollFlags(float w, float h)
{
    auto p = ImGui::GetCursorScreenPos();
    auto &io = ImGui::GetIO();
    bool edge = ImGui::IsMouseHoveringRect({p.x + w - 24, p.y}, {p.x + w, p.y + h});
    if (io.MouseDown[0])
    {
        auto down = io.MouseClickedPos[0];
        edge = down.x >= p.x + w - 24 && down.x <= p.x + w && down.y >= p.y && down.y <= p.y + h;
    }
    return edge ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar;
}
static constexpr ImU32 flowFaint = IM_COL32(95, 91, 83, 255);
static constexpr ImU32 flowRaised = IM_COL32(24, 24, 27, 255);
static void flowChip(ImVec2 p, float w, const String &text, ImU32 color = muted)
{
    ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + w, p.y + 20}, flowRaised, 10);
    labelAt(p, w, 20, text, color, .5f);
}
// Local glyphs distinguish audio types from their transport controls.
static void flowIcon(ImDrawList *d, Icon icon, ImVec2 center, float size, ImU32 color, bool editor = false)
{
    auto point = [&](float x, float y) {
        return ImVec2{center.x + (x - 8) * size / 16, center.y + (y - 8) * size / 16};
    };
    auto stroke = [&](std::initializer_list<ImVec2> points) {
        for (auto v : points)
            d->PathLineTo(point(v.x, v.y));
        d->PathStroke(color, 0, 1.25f);
    };
    switch (icon)
    {
    case Icon::Wave:
        stroke({{1, 8}, {3, 8}, {4.5f, 4}, {7.5f, 12}, {10.5f, 2}, {12.5f, 8}, {15, 8}});
        break;
    case Icon::Play:
        stroke({{9, 1.5f}, {3, 9}, {8, 9}, {7, 14.5f}, {13, 7}, {8, 7}, {9, 1.5f}});
        break;
    case Icon::Folder:
        stroke({{1.5f, 4.5f},
                {1.5f, 13},
                {14.5f, 13},
                {14.5f, 5.5f},
                {8, 5.5f},
                {6.5f, 3.5f},
                {1.5f, 3.5f},
                {1.5f, 4.5f}});
        break;
    case Icon::Gear:
        d->AddCircle(center, size * .14f, color);
        for (int i = 0; i < 8; ++i)
        {
            float a = IM_PI * i / 4;
            stroke(
                {{8 + 4.5f * std::cos(a), 8 + 4.5f * std::sin(a)}, {8 + 6.5f * std::cos(a), 8 + 6.5f * std::sin(a)}});
        }
        break;
    case Icon::Target:
        d->AddCircle(center, size * .375f, color);
        d->AddCircle(center, size * .125f, color);
        break;
    case Icon::Link:
        for (float y : {4.f, 12.f})
        {
            d->AddCircle(point(3, y), size * .1f, color);
            stroke({{4.6f, y}, {7.6f, y}, {10.6f, 8}});
        }
        d->AddCircle(point(13, 8), size * .1f, color);
        break;
    case Icon::Maximize:
        for (float a : {-1.f, 1.f})
            for (float b : {-1.f, 1.f})
                stroke({{8 + 3 * a, 8 + 6 * b}, {8 + 6 * a, 8 + 6 * b}, {8 + 6 * a, 8 + 3 * b}});
        break;
    case Icon::Sequence:
        if (editor)
        {
            stroke({{6, 12}, {6, 3}, {13, 1.5f}, {13, 10.5f}});
            d->AddCircle(point(4.5f, 12), size * .1125f, color);
            d->AddCircle(point(11.5f, 10.5f), size * .1125f, color);
        }
        else
            for (float x : {2.f, 7.f, 12.f})
                d->AddRect(point(x, 4), point(x + (x == 12 ? 2 : 3), 12), color);
        break;
    case Icon::Stop:
        d->AddRect(point(3.5f, 3.5f), point(12.5f, 12.5f), color, 1);
        break;
    case Icon::Pause:
        for (float x : {5.f, 11.f})
            stroke({{x, 3}, {x, 13}});
        break;
    case Icon::Check:
        stroke({{3, 8.5f}, {6, 11.5f}, {13, 4.5f}});
        break;
    case Icon::Grid:
        d->AddRect(point(2, 2), point(14, 14), color, 2);
        for (float v : {5.5f, 8.f, 10.5f})
            d->AddCircleFilled(point(v, v), 1.1f, color);
        break;
    case Icon::Jobs:
        d->AddRect(point(2, 4), point(14, 13), color, 1);
        stroke({{2, 7}, {14, 7}});
        stroke({{6, 4}, {6, 2}, {10, 2}, {10, 4}});
        break;
    case Icon::Sliders:
        if (editor)
        {
            stroke({{2, 4}, {9, 4}});
            stroke({{12, 4}, {14, 4}});
            stroke({{2, 12}, {5, 12}});
            stroke({{8, 12}, {14, 12}});
            d->AddCircle(point(10.5f, 4), size * .094f, color);
            d->AddCircle(point(6.5f, 12), size * .094f, color);
            break;
        }
        for (float x : {3.f, 8.f, 13.f})
        {
            float y = x == 3 ? 9.f : x == 8 ? 7.f : 11.f;
            stroke({{x, 2}, {x, 14}});
            stroke({{x - 1.6f, y}, {x + 1.6f, y}});
        }
        break;
    case Icon::Graph:
        stroke({{14, 4}, {10, 4}, {6, 8}, {2, 8}});
        stroke({{6, 8}, {10, 12}, {14, 12}});
        break;
    case Icon::Refresh:
        stroke({{3, 7}, {3, 5}, {12, 5}, {10, 3}});
        stroke({{13, 9}, {13, 11}, {4, 11}, {6, 13}});
        break;
    default:
        ui::draw_icon(d, icon, center, size, color);
    }
}
static bool flowTool(const char *id, Icon icon, const char *hint, bool on = false, bool property = false)
{
    using namespace ImGui;
    if (icon == Icon::Play)
        return ui::icon_button(id, icon, hint, on);
    auto p = GetCursorScreenPos();
    ImVec2 size = property ? ImVec2(32, 34) : ImVec2(26, 24);
    bool clicked = InvisibleButton(id, size);
    auto d = GetWindowDrawList();
    ImVec2 center{p.x + size.x / 2, p.y + size.y / 2};
    if (on || IsItemHovered())
        d->AddRectFilled(p, GetItemRectMax(),
                         !on        ? ui::tok().hover
                         : property ? IM_COL32(17, 17, 19, 255)
                                    : tint(gold, .15f),
                         5);
    if (icon == Icon::Graph)
    {
        ImVec2 a{center.x - 6, center.y + 6};
        d->AddBezierCubic(a, {a.x + 4, a.y}, {a.x + 4, a.y - 11}, {a.x + 12, a.y - 12}, muted, 1.4f);
        d->AddLine(a, {a.x, a.y - 12}, flowFaint);
        d->AddLine(a, {a.x + 12, a.y}, flowFaint);
    }
    else
        flowIcon(d, icon, center, 16, on ? gold : muted, property);
    SetItemTooltip("%s", hint);
    return clicked;
}
static bool flowBankButton()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    bool pressed = InvisibleButton("Generate bank", {CalcTextSize("Generate bank").x + 36, 28});
    GetWindowDrawList()->AddRectFilled(p, GetItemRectMax(), IsItemHovered() ? lightGold : gold, 4);
    flowIcon(GetWindowDrawList(), Icon::Jobs, {p.x + 17, p.y + 14}, 14, dark);
    labelAt({p.x + 30, p.y}, GetItemRectSize().x - 30, 28, "Generate bank", dark);
    return pressed;
}
static bool flowButton(const char *id, ImVec2 p, float width, const String &text, Icon icon, bool active = false,
                       bool tabStyle = false)
{
    using namespace ImGui;
    SetCursorScreenPos(p);
    float h = tabStyle ? 34.f : 22.f;
    bool click = InvisibleButton(id, {width, h});
    auto d = GetWindowDrawList();
    bool hover = IsItemHovered();
    if (active && tabStyle)
        d->AddRectFilled({p.x, p.y + h - 2}, GetItemRectMax(), gold);
    else if (!tabStyle || hover)
        d->AddRectFilled(p, GetItemRectMax(), active ? gold : hover ? ui::tok().hover : dark, 4);
    auto color = active && !tabStyle ? dark : active || hover ? ink : muted;
    if (icon != Icon::None)
        flowIcon(d, icon, {p.x + (text.empty() ? width * .5f : 15), p.y + h * .5f}, tabStyle ? 13.f : 14.f, color,
                 tabStyle);
    float pad = icon != Icon::None && !text.empty() ? 23.f : 0.f;
    labelAt({p.x + pad, p.y}, width - pad, h, text, color, .5f);
    return click;
}
void flowMode(ImVec2 p)
{
    if (flowButton("flow view", p, 45, "Flow", Icon::None, !matrix))
        matrix = false;
    if (flowButton("matrix view", {p.x + 45, p.y}, 55, "Matrix", Icon::None, matrix))
        matrix = true;
    RSR_TUT_TARGET("reaudition.mix.matrix");
}
static bool flowDropdown(const char *id, const String &text, float width, Icon icon = Icon::None)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    bool clicked = InvisibleButton(id, {width, 26});
    auto d = GetWindowDrawList();
    bool brand = icon == Icon::Wave;
    d->AddRectFilled(p, GetItemRectMax(), IsItemHovered() ? ui::tok().hover : brand ? tint(gold, .15f) : dark, 4);
    if (icon != Icon::None)
    {
        if (brand)
            flowIcon(d, icon, {p.x + 14, p.y + 13}, 14, gold);
        else
            for (float dx : {9.f, 15.f})
                for (float dy : {8.f, 14.f})
                    d->AddRect({p.x + dx, p.y + dy}, {p.x + dx + 5, p.y + dy + 5}, ink, 1);
    }
    float offset = icon == Icon::None ? 8.f : 27.f;
    labelAt({p.x + offset, p.y}, width - offset - 19, 26, text, ink);
    ui::draw_icon(d, Icon::ChevronDown, {p.x + width - 12, p.y + 13}, 12, brand ? gold : muted);
    return clicked;
}
void flowMenu()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    const char *title = studioConsole ? "Studio" : "Signal flow";
    float span = std::max(90.f, CalcTextSize(title).x + 49);
    if (flowDropdown("mode", title, span, Icon::Grid))
        OpenPopup("flow workspace");
    SetNextWindowSize({std::min(GetIO().DisplaySize.x, 460.f), 0});
    if (BeginPopup("flow workspace"))
    {
        if (MenuItem("Studio"))
        {
            tab = 0;
            eventEditor = true;
        }
        if (MenuItem("Mix"))
            mix = true;
        if (MenuItem("Signal flow"))
        {
            tab = 0;
            studioConsole = eventEditor = false;
        }
        if (MenuItem("Studio Flow"))
        {
            tab = 2;
            studioConsole = true;
        }
        Separator();
        if (MenuItem("Sound"))
            tab = 1;
        if (MenuItem("Flow"))
            tab = 2;
        if (MenuItem("DSP chains"))
            tab = 3;
        if (MenuItem("Batch"))
            tab = 4;
        if (MenuItem("Rack"))
        {
            tab = 3;
            lanes = false;
        }
        if (MenuItem("Lanes"))
        {
            lanes = true;
            tab = 1;
        }
        if (MenuItem("Library"))
            left = 3;
        if (MenuItem("Find commands"))
            commands = true;
        MenuItem("Mixer", nullptr, &studioConsole);
        MenuItem("Edit clips", nullptr, &eventEditor);
        Separator();
        flowTools();
        EndPopup();
    }
    if (!studioConsole && GetWindowWidth() > 900)
        flowMode({p.x + span + 5, p.y + 2});
}
void flowProperties(float h)
{
    using namespace ImGui;
    PushStyleColor(ImGuiCol_ChildBg, dark);
    BeginChild("flow properties", {38, h});
    PopStyleColor();
    const char *sections[] = {"Inspector", "Game parameters", "Transitions", "Positioning",
                              "Sound",     "Advanced",        "Banks"};
    int index = 0;
    for (auto icon : {Icon::Sliders, Icon::Graph, Icon::Link, Icon::Target, Icon::Wave, Icon::Gear, Icon::Jobs})
    {
        PushID(index);
        SetCursorPos({3, 6.f + 36 * index});
        if (flowTool("section", icon, sections[index], index == 0, true))
        {
            studioDetails = true;
            if (index == 1)
            {
                tab = 3;
                curves = true;
            }
            if (index == 2)
                transitions = true;
            if (index == 4)
                tab = 1;
            if (index == 5)
                advanced = true;
            if (index == 6)
                drawer = Drawer::Banks;
        }
        PopID();
        ++index;
    }
    EndChild();
}

// Draw a continuous envelope from decoded peaks. Short previews and the full
// stereo trace use the same time mapping, including reversed and slipped clips.
void flowWave(const Clip &sound, ImVec2 p, float w, float h, float opacity, int channelIndex = -1,
              ImU32 hueColor = gold, const unsigned char *peaks = nullptr, int samples = 0)
{
    if (w < 2 || h <= 0 || sound.end <= sound.start)
        return;
    auto d = ImGui::GetWindowDrawList();
    int count = peaks ? samples - 1 : std::max(2, int(w / 2.2f));
    // A steep transient can span several rows within 1 pixel. Widen the
    // antialias fringe with the slope, keeping the envelope itself at scale.
    const float mid = p.y + h * .5f;
    const float gain = linear(sound.gain);
    const auto uv = ImGui::GetFontTexUvWhitePixel();
    const auto clear = tint(hueColor, 0);
    auto sample = [&](int j) {
        if (peaks)
            return h * .5f * peaks[j] / 255.f;
        float t = float(j) / count;
        if (sound.reverse)
            t = 1 - t;
        float value = 0;
        if (channelIndex < 0)
            value = amplitude(sound, t, float(count));
        else
        {
            float time = sound.start + sound.slip + t * (sound.end - sound.start);
            if (time >= 0 && time < audio.length)
            {
                size_t k = std::min(audio.stereoPeaks.size() - 1, size_t(time * audio.rate / 32));
                value = std::min(1.f, audio.stereoPeaks[k][channelIndex] * gain);
            }
        }
        return value * h * .5f;
    };
    float prev = sample(0), radius = prev;
    d->PrimReserve(count * 18, (count + 1) * 4);
    for (int j = 0; j <= count; ++j)
    {
        float nextRadius = j == count ? radius : sample(j + 1);
        float x = p.x + w * j / count;
        float slope = (nextRadius - prev) * count / (2 * w);
        float fringe = std::min(5.f, std::sqrt(1 + slope * slope));
        float inner = std::max(0.f, radius - .5f * fringe);
        float outer = std::min(h * .5f, inner + fringe);
        auto color = tint(hueColor, opacity * std::min(1.f, radius * 2 / fringe));
        prev = radius;
        radius = nextRadius;
        if (j)
        {
            for (int edge = 0; edge < 3; ++edge)
            {
                unsigned v = d->_VtxCurrentIdx - 4 + edge;
                for (unsigned index : {v, v + 4, v + 5, v, v + 5, v + 1})
                    d->PrimWriteIdx(ImDrawIdx(index));
            }
        }
        d->PrimWriteVtx({x, mid - outer}, uv, clear);
        d->PrimWriteVtx({x, mid - inner}, uv, color);
        d->PrimWriteVtx({x, mid + inner}, uv, color);
        d->PrimWriteVtx({x, mid + outer}, uv, clear);
    }
}
static void flowMeter(float x, float y, float h, float v, float width = 8)
{
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled({x, y}, {x + width, y + h}, IM_COL32(27, 27, 30, 255), 2);
    float top = y + h - std::round(h * std::clamp(v, 0.f, 1.f));
    if (top >= y + h)
        return;
    d->PushClipRect({x, top}, {x + width, y + h}, true);
    auto segment = [&](float a, float b, ImU32 first, ImU32 last) {
        d->AddRectFilledMultiColor({x, y + h * a}, {x + width, y + h * b}, first, first, last, last);
    };
    segment(0, .15f, red, lightGold);
    segment(.15f, .4f, lightGold, gold);
    segment(.4f, 1, gold, bronze);
    d->PopClipRect();
}
static void flowGain(ImVec2 p, float width, float level, float h = 5)
{
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + width, p.y + h}, IM_COL32(27, 27, 30, 255), 2);
    if (level <= 0)
        return;
    d->PushClipRect(p, {p.x + width * std::min(level, 1.f), p.y + h}, true);
    auto stop = [&](float a, float b, ImU32 ca, ImU32 cb) {
        d->AddRectFilledMultiColor({p.x + width * a, p.y}, {p.x + width * b, p.y + h}, ca, cb, cb, ca);
    };
    stop(0, .6f, bronze, gold);
    stop(.6f, .85f, gold, lightGold);
    stop(.85f, 1, lightGold, red);
    d->PopClipRect();
}
static String flowDb(float v)
{
    return v > 0 ? number(20 * std::log10(v), "%.1f") : "n/a";
}
float flowGraphHeight() const
{
    if (studioConsole && expandedMixer && !buses.empty())
        return std::clamp(std::floor((ImGui::GetContentRegionAvail().y + 34) * .47f), 330.f, 470.f);
    const float below = studioConsole ? 35.f + 199 + 2 + 34 + 45 : 35.f + 244;
    return std::clamp(ImGui::GetContentRegionAvail().y - below, studioConsole ? 330.f : 396.f,
                      studioConsole ? 470.f : 540.f);
}
void drawSettings(const Action &item, ImVec2 pos, float width)
{
    float y = pos.y + 24;
    for (auto &line : item.settings)
    {
        labelAt({pos.x + 10, y}, width - 18, 19, line, ink);
        y += 19;
    }
}
template <class Branches>
void flowCanvas(const Branches &branches, const std::vector<String> &routes,
                const std::vector<const Clip *> &representatives)
{
    using namespace ImGui;
    auto &list = eventActions();
    auto p = GetCursorScreenPos();
    float width = std::max(900.f, GetContentRegionAvail().x), space = std::max(1.f, GetContentRegionAvail().y);
    const float designWidth = studioConsole ? 1173.f : 1153.f;
    float sx = std::min(1.f, width / designWidth);
    float margin = std::max(0.f, (width - designWidth) * .5f);
    auto d = GetWindowDrawList();
    // Lay out each action's fan as a block. Additional takes push later
    // actions down without increasing the pitch of all the other rows.
    const float full = studioConsole ? 470.f : 540.f;
    float viewport = flowFocus ? full : flowGraphHeight();
    const float inset = std::min(64.f, (full - viewport) * (studioConsole ? .56f : .54f));
    // Only trim the empty bands at the top and bottom until the graph
    // needs tighter rows. Never scale the nodes or the 80 px take pitch.
    const float gap = std::clamp(viewport - (250 - inset) - (studioConsole ? 70 : 83), 85.f, 150.f);
    const float fanGap = std::clamp(gap - 35, 77.f, 100.f);

    std::vector<float> rows, targets;
    float y = (list.size() == 1 ? 220.f : list.size() == 2 ? 145.f : 90.f) - inset;
    float height = viewport;
    size_t j = 0;
    for (auto &item : list)
    {
        size_t first = j;
        while (j < branches.size() && branches[j].action == int(rows.size()))
            ++j;
        constexpr float pitch = 80;
        float offset = j - first > 1 ? 20.f : 0.f;
        rows.push_back(y);
        for (size_t k = first; k < j; ++k)
            targets.push_back(y - offset + pitch * (k - first));
        if (!item.settings.empty())
        {
            float block = 32.f + 19 * item.settings.size();
            height = std::max(height, y + std::max(0.f, item.y) + block + 10);
            y += std::max(gap, block + 16);
            continue;
        }
        height = std::max(height, std::max(y + item.y + 70, targets.back() + 70));
        y = j - first > 1 ? targets.back() + fanGap : y + std::min(150.f, gap + (100 - fanGap) * .5f);
    }
    const float centerShift = std::max(inset, (full - viewport) * (studioConsole ? .57f : .50f));
    auto busY = [&](int i) {
        return (routes.size() == 1 ? 205.f : 110.f + i * 152) - centerShift;
    };
    if (!routes.empty())
        height = std::max(height, busY(int(routes.size()) - 1) + 108);
    if (flowFocus)
        height = std::max(height, space);

    float canvas = std::floor(height);
    auto at = [&](float x, float row) -> ImVec2 {
        return {p.x + std::round(margin + x * sx), p.y + std::round(row)};
    };
    auto wire = [&](ImVec2 from, ImVec2 to, bool lit = false) {
        float mid = (from.x + to.x) * .5f;
        d->AddBezierCubic(from, {mid, from.y}, {mid, to.y}, to, lit ? gold : IM_COL32(74, 68, 54, 255),
                          lit ? 2.f : 1.5f, 32);
    };
    auto outputX = studioConsole ? 1040.f : 1045.f;
    PushClipRect(p, {p.x + width, p.y + canvas}, true);
    d->AddRectFilled(p, {p.x + width, p.y + canvas}, IM_COL32(13, 13, 15, 255));
    for (float gy = p.y + 11; gy < d->GetClipRectMax().y; gy += 22)
        if (gy >= d->GetClipRectMin().y)
            for (float gx = p.x + 11; gx < p.x + width; gx += 22)
                d->AddRectFilled({gx - 1, gy - 1}, {gx + 1, gy + 1}, IM_COL32(28, 28, 32, 255));
    for (int i = 0; i < int(list.size()); ++i)
        wire(at(150, 250 - centerShift), at(250 + list[i].x / sx, rows[i] + list[i].y + 30), true);
    for (size_t k = 0; k < branches.size(); ++k)
    {
        auto &[i, outputs, sound, name] = branches[k];
        wire(at(470 + list[i].x / sx, rows[i] + list[i].y + 30), at(560, targets[k] + 20), i == actionIndex);
        for (int route : outputs)
            wire(at(780, targets[k] + 20), at(studioConsole ? 850.f : 860.f, busY(route) + 40 - 2 * route));
    }
    for (int i = 0; i < int(routes.size()); ++i)
        wire(at(1000, busY(i) + 40 - 2 * i), at(1040, 240 - centerShift));
    auto node = [&](const char *id, ImVec2 pos, float w, float h, String kind, const String &name,
                    bool selectedNode = false, const Clip *sound = nullptr, bool action = false,
                    const unsigned char *peaks = nullptr, const Action *settings = nullptr) {
        if (settings)
            h = 32.f + 19 * settings->settings.size();
        w = std::round(sx * w);
        SetCursorScreenPos(pos);
        InvisibleButton(id, {w, h});
        bool clicked = IsItemClicked();
        if (!IsItemVisible())
            return clicked;
        auto end = GetItemRectMax();
        if (selectedNode)
            d->AddRectFilled({pos.x - 3, pos.y - 3}, {end.x + 3, end.y + 3}, tint(gold, .134f), 11);
        d->AddRectFilled(pos, end, IsItemHovered() ? ui::tok().hover : IM_COL32(21, 21, 23, 255), 8);
        d->AddRect(pos, end, selectedNode ? gold : IM_COL32(45, 45, 51, 255), 8);
        ui::push_font_small();
        labelAt({pos.x + 11, pos.y + 9}, w - 20, 15, kind, muted);
        ui::pop_font();
        if (settings)
            drawSettings(*settings, pos, w);
        else
            labelAt({pos.x + 11, pos.y + 24}, w - 20, 17, name, ink);
        if (sound && h > 53)
        {
            if (sound->asset != decodedId)
                requestOverview(sound->asset);
            float wave = action ? 24.f : 16.f;
            flowWave(*sound, {pos.x + 11, pos.y + (action ? 46 : 44)}, w - 24, wave,
                     action ? (selectedNode ? .8f : .6f) : (flowExample && peaks == flowExample->takes[2] ? .5f : .7f),
                     -1, gold, peaks, 89);
        }
        SetItemTooltip("%s   %s", kind.c_str(), name.c_str());
        return clicked;
    };
    if (node("event", at(20, 225 - centerShift), 130, 49, "Event", events.empty() ? audition() : events[selected],
             flowSelection.part == FlowPart::Event))
    {
        selectFlow(FlowPart::Event);
        left = 1;
    }
    auto master = at(outputX, 205 - centerShift);
    if (node("master", master, 90, 115, "Output", "Master", flowSelection.part == FlowPart::Output))
    {
        selectFlow(FlowPart::Output);
        if (GetMouseClickedCount(0) == 2)
            tab = 3;
        busIndex = 0;
    }
    for (int ch = 0; ch < 2; ++ch)
        flowMeter(master.x + 11 + ch * 9, master.y + 46, 60, meterLevel("", ch), 7);
    for (int i = 0; i < int(list.size()); ++i)
    {
        auto &item = list[i];
        PushID(i);
        String kind = "Action " + std::to_string(i + 1);
        if (item.delay > 0)
            kind += " pre-delay " + compact(item.delay) + " ms";
        bool selector = item.kind == "Switch";
        if (selector)
        {
            String key = item.target.substr(item.target.find_last_of('_') + 1);
            if (!key.empty())
                key[0] = char(std::toupper(static_cast<unsigned char>(key[0])));
            kind += " switch " + key;
        }
        if (node("action", at(250 + item.x / sx, rows[i] + item.y), 220, representatives[i] ? 79.f : 49.f,
                 item.settings.empty() ? kind : kind + "  " + item.kind,
                 (selector ? "Play" : item.kind) + " " + item.target,
                 flowSelection.part == FlowPart::Action && i == actionIndex, representatives[i], true,
                 flowExample && i < 3 ? flowExample->actions[i] : nullptr, item.settings.empty() ? nullptr : &item))
        {
            selectFlow(FlowPart::Action);
            actionIndex = i;
        }
        if (IsItemActive())
        {
            item.x = std::clamp(item.x + GetIO().MouseDelta.x, 0.f, width * .2f);
            item.y = std::max(-10.f, item.y + GetIO().MouseDelta.y);
        }
        PopID();
    }
    for (size_t k = 0; k < branches.size(); ++k)
    {
        auto &[i, outputs, sound, name] = branches[k];
        auto &item = list[i];
        PushID(int(k));
        String kind = item.kind == "Play" ? "Sound" : item.kind;
        String caption = name ? *name : sound ? sound->name : item.target;
        if (item.kind == "Switch")
        {
            String choices, prefix = item.target + "_";
            int count = 0;
            for (auto &v : clips)
                if (v.name.starts_with(prefix))
                {
                    choices += (count++ ? " " : "") + v.name.substr(prefix.size());
                }
            if (count)
            {
                kind += " " + std::to_string(count) + (count == 1 ? " choice" : " choices");
                caption = choices;
            }
        }
        else if (sound && item.kind == "Play")
        {
            caption = flowSoundName(caption);
        }
        bool waveform = sound && item.kind != "Switch";
        if (node("target", at(560, targets[k]), 220, waveform ? 69.f : 49.f, kind, caption,
                 flowSelection.part == FlowPart::Target && flowSelection.index == int(k), waveform ? sound : nullptr,
                 false, flowExample && k < 3 ? flowExample->takes[k] : nullptr,
                 item.settings.empty() ? nullptr : &item))
        {
            selectFlow(FlowPart::Target, int(k), sound ? sound->name : caption);
            actionIndex = i;
            if (sound)
            {
                clip = int(sound - clips.data());
                eventPreview = false;
                if (native.decode)
                    selectBankAudio(false);
                if (GetMouseClickedCount(0) == 2)
                    tab = 1;
            }
        }
        if (sound)
            RSR_TUT_TARGET("reaudition.mix.flow_sound");
        PopID();
    }
    for (int i = 0; i < int(routes.size()); ++i)
    {
        PushID(i);
        auto &key = routes[i];
        auto pos = at(850, busY(i));
        if (node("bus", pos, 150, 94, "Bus", key.empty() ? "Master" : key,
                 flowSelection.part == FlowPart::Bus && flowSelection.index == i))
        {
            selectFlow(FlowPart::Bus, i, key);
            for (int b = 0; b < int(buses.size()); ++b)
                if (buses[b].first == key)
                    busIndex = b;
            if (GetMouseClickedCount(0) == 2)
                tab = 3;
        }
        float level = std::max(meterLevel(key, 0), meterLevel(key, 1));
        String db = flowPeakDb.contains(key) ? flowPeakDb.at(key) : flowDb(level);
        ui::push_font_small();
        float textWidth = CalcTextSize(db.c_str()).x + 1;
        float bar = std::max(5.f, sx * 150 - 25 - textWidth);
        // The bus peak fill is drawn at the nominal track scale and
        // clipped to the space left by the dB readout.
        d->PushClipRect({pos.x + 11, pos.y + 50}, {pos.x + 11 + bar, pos.y + 55}, true);
        flowGain({pos.x + 11, pos.y + 50}, flowExample ? (studioConsole ? 100.f : 110.f) * sx : bar,
                 flowBusLevels.contains(key) ? flowBusLevels.at(key) : level);
        d->PopClipRect();
        labelAt({pos.x + bar + 15, pos.y + 43}, textWidth, 18, db, ink, 1);
        ui::pop_font();
        if (auto found = channels.find(key); found != channels.end())
        {
            float x = 11;
            ui::push_font_small();
            for (auto &effect : found->second.current().fx)
            {
                String name = effect.name == "Lowpass" ? "LPF" : effect.name;
                float span = CalcTextSize(name.c_str()).x + 13;
                if (x + span > sx * 150 - 4)
                    break;
                flowChip({pos.x + x, pos.y + 65}, span, name);
                x += span + 4;
            }
            ui::pop_font();
        }
        PopID();
    }
    PopClipRect();
    if (studioConsole || GetWindowWidth() <= 900)
        flowMode({p.x + width - 141, p.y + 11});
    SetCursorScreenPos({p.x + width - (studioConsole ? 38 : 90), p.y + (studioConsole ? 9 : canvas - 36)});
    if (flowTool("flow focus", Icon::Maximize, "Fit graph", flowFocus))
    {
        flowFocus = !flowFocus;
        for (auto &item : list)
            item.x = item.y = 0;
    }
    RSR_TUT_TARGET("reaudition.mix.fit_graph");
    if (!studioConsole)
        flowChip({p.x + width - 60, p.y + canvas - 34}, 48, number(100 * std::min(1.f, sx), "%.0f%%"));
    RSR_TUT_TARGET_RECT("reaudition.mix.flow_graph", p, ImVec2(p.x + width, p.y + canvas));
    SetCursorScreenPos({p.x, p.y + canvas});
    Dummy({width, 0});
}

void flowSpectrum(const Clip &sound, ImVec2 p, float w, float h)
{
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, IM_COL32(11, 11, 12, 255));
    // The energy ramp runs from a nearly black floor through bronze
    // and gold to a pale highlight at full scale.
    static constexpr int stops[][3] = {{16, 14, 12}, {70, 46, 10}, {190, 140, 45}, {240, 210, 120}, {255, 248, 225}};
    auto cell = [&](int j, int k, int columns, int bins, int level) {
        if (level < 7)
            return;
        float dx = w / columns, dy = h / bins;
        int r = std::min(255, level + 16);
        int i = 1;
        while (stops[i][0] < r)
            ++i;
        const auto &lo = stops[i - 1], &hi = stops[i];
        float f = float(r - lo[0]) / (hi[0] - lo[0]);
        int g = int(std::round(lo[1] + f * (hi[1] - lo[1])));
        int b = int(std::round(lo[2] + f * (hi[2] - lo[2])));
        d->AddRectFilled({p.x + dx * j, p.y + dy * k},
                         {p.x + std::min(w, dx * (j + 1) + .6f), p.y + std::min(h, dy * (k + 1) + .6f)},
                         IM_COL32(r, g, b, 255));
    };
    if (flowExample)
    {
        const auto &demo = *flowExample;
        for (int j = 0; j < demo.frames; ++j)
            for (int k = 0; k < demo.bins; ++k)
                cell(j, k, demo.frames, demo.bins, demo.bands[k * demo.frames + j]);
        return;
    }
    if (audio.spectrum.empty() || audio.length <= 0 ||
        (native.decode ? sound.asset != decodedId : sound.file != projectFile))
        return;
    const int bins = int(audio.spectrum.front().size());
    const int columns = std::max(1, int(w / (studioConsole ? 6.5f : 5.f)));
    for (int j = 0; j < columns; ++j)
    {
        float t = (j + .5f) / columns;
        float time = sound.start + sound.slip + (sound.reverse ? 1 - t : t) * (sound.end - sound.start);
        if (time < 0 || time >= audio.length)
            continue;
        // Average neighbouring frames to suppress isolated subpixel FFT noise.
        int last = int(audio.spectrum.size()) - 1;
        int center = std::clamp(int(time / audio.length * (last + 1)), 0, last);
        int radius = std::clamp((last + 1) / (columns * 2), 1, 3);
        int first = std::max(0, center - radius), end = std::min(last, center + radius);
        decltype(audio.spectrum)::value_type frame{};
        for (int f = first; f <= end; ++f)
            for (int k = 0; k < bins; ++k)
                frame[k] += audio.spectrum[f][k] / (end - first + 1);
        for (int k = 0; k < bins; ++k)
        {
            float v = std::clamp(frame[k] + sound.gain / 80, 0.f, 1.f);
            int level = int(260 * v * v * v * v);
            cell(j, bins - k - 1, columns, bins, level);
        }
    }
}
struct FlowHold
{
    String key;
    float level = 0;
    double time = 0;
};
std::array<FlowHold, 3> flowHolds{};
void flowMeters(ImVec2 p, float width, float height)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    float meterHeight = std::clamp(height - 125, 32.f, 120.f);
    int count = std::min(3, int(buses.size()));
    ui::push_font_small();
    // Distribute the free space around the labels, as for a flex row.
    float labels[3]{}, freeWidth = width - 12;
    for (int i = 0; i < count; ++i)
    {
        const auto &key = buses[i].first;
        labels[i] = std::clamp(CalcTextSize(key.empty() ? "Master" : key.c_str()).x, 18.f, 62.f);
        freeWidth -= labels[i];
    }
    float space = freeWidth / std::max(1, count), nextX = 6 + space * .5f;
    for (int i = 0; i < count; ++i)
    {
        const auto &key = buses[i].first;
        float x = p.x + std::round(nextX + labels[i] * .5f);
        nextX += labels[i] + space;
        labelAt({x - labels[i] * .5f, p.y + 8}, labels[i], 18, key.empty() ? "Master" : key, muted, .5f);
        auto &hold = flowHolds[i];
        float levelNow = std::max(meterLevel(key, 0), meterLevel(key, 1));
        if (hold.key != key || levelNow > hold.level || GetTime() - hold.time > .8)
            hold = {key, levelNow, GetTime()};
        float held = flowHeldLevels.contains(key) ? flowHeldLevels.at(key) : hold.level;
        for (int ch = 0; ch < 2; ++ch)
        {
            float level = meterLevel(key, ch);
            float mx = x - 9 + ch * 10;
            flowMeter(mx, p.y + 29, meterHeight, level);
            if (held > level)
            {
                float y = p.y + 27 + std::round(meterHeight * (1 - std::min(held, 1.f)));
                d->AddRectFilled({mx, y}, {mx + 8, y + 2}, lightGold);
            }
        }
        labelAt({x - 31, p.y + meterHeight + 29}, 62, 19,
                flowMeterDb.contains(key) ? flowMeterDb.at(key) : flowDb(levelNow), ink, .5f);
    }
    const auto &signal = processed.pcm.empty() ? audio : processed;
    if (!signal.shortTerm.empty())
    {
        auto frame = std::min(signal.shortTerm.size() - 1, size_t(std::max(0.f, cursor) * 10));
        float y = p.y + meterHeight + 55;
        d->AddRectFilled({p.x, y + 1}, {p.x + width, y + 2}, grid);
        auto measurement = [&](const char *name, const String &value) {
            if (y + 22 > p.y + height)
                return;
            labelAt({p.x + 12, y + 7}, 74, 19, name, muted);
            labelAt({p.x + 86, y + 7}, width - 98, 19, value, ink, 1);
            y += 22;
        };
        measurement("Short", number(signal.shortTerm[frame], "%.1f LUFS"));
        measurement("Integrated", number(signal.integrated, "%.1f LUFS"));
        measurement("True peak", flowDb(signal.interpolatedPeak) + " dBTP");
    }
    ui::pop_font();
}
void flowPreview(float height)
{
    using namespace ImGui;
    auto &sound = previewClip();
    auto p = GetCursorScreenPos();
    float w = GetContentRegionAvail().x;
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + 1}, grid);
    ++p.y;
    d->AddRectFilled(p, {p.x + w, p.y + 2}, gold);
    bool modes = studioConsole && w > 740;
    float right = p.x + w - (modes ? 293 : 33);
    flowIcon(d, Icon::Wave, {p.x + 18, p.y + 18}, 15, gold);
    float nameWidth = std::min(CalcTextSize(sound.name.c_str()).x, std::max(30.f, right - p.x - 212));
    labelAt({p.x + 34, p.y}, nameWidth, 35, sound.name, ink);
    float info = p.x + 42 + nameWidth;
    labelAt({info, p.y}, right - 169 - info, 35,
            compact(audio.rate / 1000.f) + " kHz " +
                (audio.channels == 2   ? "stereo "
                 : audio.channels == 1 ? "mono "
                                       : "") +
                number(sound.end - sound.start, "%.2f s"),
            muted);
    ui::push_font_small();
    flowChip({right - 132, p.y + 7}, 58, "In " + number(markIn, "%.3f"));
    flowChip({right - 70, p.y + 7}, 68, "Out " + number(markOut, "%.3f"));
    ui::pop_font();
    if (modes)
    {
        float x = right + 19;
        int idx = 0;
        PushID("flow preview");
        for (auto title : {"Wave", "Spectrum", "Both", "Voices"})
        {
            float span = CalcTextSize(title).x + 14;
            if (flowButton(title, {x, p.y + 6}, span, title, Icon::None, auditionView == idx))
                auditionView = idx;
            x += span;
            ++idx;
        }
        PopID();
    }
    SetCursorScreenPos({p.x + w - 32, p.y + 5});
    if (studioConsole)
    {
        if (flowTool("full preview", Icon::Maximize, "Expand preview", flowPreviewFocus))
            flowPreviewFocus = !flowPreviewFocus;
    }
    else if (flowTool("loop preview", Icon::Refresh, "Loop range", loop))
        loop = !loop;
    float span = w - (modes && !buses.empty() ? 197.f : 0.f);
    float wave = studioConsole ? span : std::round(span * 700 / 1153);
    int display = modes ? auditionView : 2;
    float trace = display == 1 ? 0 : display == 2 && studioConsole ? std::floor(height * 95 / 199) : height;
    p.y += 34;
    d->AddRectFilled(p, {p.x + span, p.y + height}, IM_COL32(17, 17, 19, 255));
    SetCursorScreenPos(p);
    if (InvisibleButton("preview", {span, height}) || IsItemActive())
    {
        float x = GetIO().MousePos.x - p.x;
        cursor = duration * std::clamp(x <= wave || studioConsole ? x / wave : (x - wave) / (span - wave), 0.f, 1.f);
    }
    if (IsItemDeactivated() && device.handle)
        startPreview(cursor);
    if (display == 3)
    {
        int count = 0;
        for (auto &v : clips)
            if (v.chosen && v.end > v.start)
                ++count;
        if (!count)
            labelAt(p, span, height, "No active voices", muted, .5f);
        float y = p.y, line = height / std::clamp(count, 1, 6);
        d->PushClipRect(p, {p.x + span, p.y + height}, true);
        for (auto &v : clips)
        {
            if (!v.chosen || v.end <= v.start)
                continue;
            flowWave(v, {p.x + span * v.delay / duration, y}, span * (v.end - v.start) * v.stretch / duration, line,
                     .55f);
            labelAt({p.x + 6, y}, span - 12, line, v.name, ink);
            y += line;
            if (y + line > p.y + height + .5f)
                break;
        }
        d->PopClipRect();
    }
    else if (trace)
    {
        bool stereo =
            !audio.stereoPeaks.empty() && (native.decode ? sound.asset == decodedId : sound.file == projectFile);
        int n = stereo ? 2 : 1;
        for (int ch = 0; ch < n; ++ch)
            flowWave(sound, {p.x, p.y + ch * trace / n}, wave, trace / n, ch ? .75f : .9f, stereo ? ch : -1, gold,
                     flowExample ? (ch ? flowExample->right : flowExample->left) : nullptr,
                     flowExample ? flowExample->samples : 0);
        float length = std::max(.001f, sound.end - sound.start);
        auto boundary = [&](float marker) {
            return std::clamp((marker - sound.start) / length, 0.f, 1.f);
        };
        float a = p.x + std::round((flowExample ? flowExample->in : boundary(markIn)) * wave);
        float b = p.x + std::round((flowExample ? flowExample->out : boundary(markOut)) * wave);
        d->AddRectFilled(p, {a, p.y + trace}, IM_COL32(0, 0, 0, 115));
        d->AddRectFilled({b, p.y}, {p.x + wave, p.y + trace}, IM_COL32(0, 0, 0, 115));
        if (studioConsole)
        {
            for (float x : {a, b})
                d->AddRectFilled({x - 1, p.y}, {x + 1, p.y + trace}, tint(lightGold, .5f));
        }
        if (stereo)
            d->AddRectFilled({p.x, p.y + std::floor(trace / 2)}, {p.x + wave, p.y + std::floor(trace / 2) + 1},
                             IM_COL32(42, 42, 47, 255));
    }
    if (display == 1 || display == 2)
    {
        float x = studioConsole ? 0 : wave + 1;
        float y = studioConsole && trace ? trace + 1 : 0;
        if (x > 0)
            d->AddRectFilled({p.x + x - 1, p.y}, {p.x + x, p.y + height}, grid);
        if (y > 0)
            d->AddRectFilled({p.x, p.y + y - 1}, {p.x + span, p.y + y}, grid);
        flowSpectrum(sound, {p.x + x, p.y + y}, span - x, height - y);
    }
    float head = p.x + std::round(wave * std::clamp(cursor / duration, 0.f, 1.f));
    d->AddRectFilled({head - 1, p.y}, {head + 1, p.y + (trace ? trace : height)}, IM_COL32(255, 244, 207, 255));
    if (w > span)
    {
        d->AddLine({p.x + span, p.y}, {p.x + span, p.y + height}, grid);
        flowMeters({p.x + span + 1, p.y}, w - span - 1, height);
    }
    SetCursorScreenPos({p.x, p.y + height});
    Dummy({w, 0});
}
void flowShelf()
{
    using namespace ImGui;
    float width = GetContentRegionAvail().x;
    auto p = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, {p.x + width, p.y + 2}, grid);
    p.y += 2;
    d->AddRectFilled(p, {p.x + width, p.y + 2}, gold);
    SetCursorScreenPos(p);
    if (InvisibleButton("mixer fold", {75, 34}))
        expandedMixer = !expandedMixer;
    flowIcon(d, Icon::Sliders, {p.x + 18, p.y + 17}, 14, gold);
    labelAt({p.x + 33, p.y}, 42, 34, "Mixer", ink);
    ui::push_font_small();
    flowChip({p.x + 75, p.y + 7}, 62, std::to_string(buses.size()) + " buses");
    ui::pop_font();
    SetCursorScreenPos({p.x + width - 98, p.y + 4});
    if (pick("Bus", false, 59, Icon::Plus))
        left = 2;
    next();
    if (flowTool("fold", expandedMixer ? Icon::ChevronDown : Icon::ChevronRight, "Mixer"))
        expandedMixer = !expandedMixer;
    SetCursorScreenPos({p.x, p.y + 34});
    if (!expandedMixer)
    {
        for (int i = 0; i < int(buses.size()); ++i)
        {
            if (i)
                next();
            auto &name = buses[i].first;
            PushID(i);
            if (pick(name.empty() ? "Master" : name.c_str(), i == busIndex))
            {
                busIndex = i;
                expandedMixer = true;
            }
            PopID();
            if (GetContentRegionAvail().x < 100)
                break;
        }
        return;
    }
    const float strips = std::clamp(GetContentRegionAvail().y, 138.f, 216.f);
    BeginChild("flow strips", {width, strips}, 0, ImGuiWindowFlags_HorizontalScrollbar);
    const float travel = std::min(120.f, strips - 78);
    auto row = GetCursorScreenPos();
    for (int i = 0; i < int(buses.size()); ++i)
    {
        auto &[name, gain] = buses[i];
        auto &c = channels[name];
        PushID(i);
        float x = row.x + 86 * i;
        SetCursorScreenPos({x, row.y});
        if (InvisibleButton("bus", {86, 24}))
            busIndex = i;
        auto draw = GetWindowDrawList();
        if (busIndex == i || IsItemHovered())
            draw->AddRectFilled({x, row.y}, {x + 85, row.y + strips}, tint(gold, .065f));
        draw->AddLine({x + 85, row.y}, {x + 85, row.y + strips}, grid);
        ui::push_font_small();
        labelAt({x, row.y}, 85, 24, name.empty() ? "Master" : name, ink, .5f);
        ui::pop_font();
        SetCursorScreenPos({x + 16, row.y + 24});
        if (fader(gain, gainFloorDb, gainCeilDb, 32, travel, gold))
        {
            if (name.empty())
                gain = std::min(gain, 0.f);
            busIndex = i;
            sendMix();
        }
        for (int ch = 0; ch < 2; ++ch)
            flowMeter(x + 43 + 8 * ch, row.y + 24, travel, meterLevel(name, ch), 6);
        labelAt({x, row.y + 25 + travel}, 85, 20, number(gain, "%+.1f"), muted, .5f);
        SetCursorScreenPos({x + 13, row.y + 46 + travel});
        if (pick("M", c.mute, 28))
        {
            c.mute = !c.mute;
            sendMix();
        }
        next();
        if (pick("S", c.solo, 28))
        {
            c.solo = !c.solo;
            sendMix();
        }
        PopID();
    }
    auto &bus = buses[busIndex].first;
    float x = row.x + 86 * buses.size() + 16;
    float span = std::max(210.f, width - (x - row.x) - 16);
    labelAt({x, row.y + 2}, span, 26, (bus.empty() ? "Master" : bus) + String(" DSP"), muted);
    auto &c = channel();
    for (int i = 0; i < int(c.current().fx.size()); ++i)
    {
        SetCursorScreenPos({x, row.y + 29 + i * 34.f});
        PushID(i);
        auto card = GetCursorScreenPos();
        GetWindowDrawList()->AddRectFilled(card, {card.x + span, card.y + 30}, flowRaised, 6);
        const auto &name = c.current().fx[i].name;
        const char *label = name == "Lowpass" ? "Low pass" : name == "Compress" ? "Compressor" : name.c_str();
        if (pick(label, i == c.slot, span, Icon::Sliders, 30))
        {
            c.slot = i;
            tab = 3;
        }
        PopID();
    }
    EndChild();
}
void flowEditor()
{
    using namespace ImGui;
    float width = GetContentRegionAvail().x;
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {4, 0});
    if (studioConsole)
    {
        auto p = GetCursorScreenPos();
        auto x = p.x;
        auto item = [&](const char *title, Icon icon, bool on = false) {
            float w = CalcTextSize(title).x + 35;
            bool clicked = flowButton(title, {x, p.y}, w, title, icon, on, true);
            x += w + 1;
            return clicked;
        };
        if (item("Event", Icon::Play))
            tab = 0;
        if (item("Flow", Icon::Link, true))
            matrix = false;
        RSR_TUT_CONTROL("reaudition.mix.tab_flow");
        if (item("DSP chains", Icon::Sliders))
            tab = 3;
        RSR_TUT_CONTROL("reaudition.mix.tab_dsp");
        if (width > 745)
        {
            if (item("Controls", Icon::Gear))
            {
                tab = 3;
                curves = true;
            }
            if (item("Transitions", Icon::Sequence))
            {
                transitions = studioDetails = true;
            }
            if (item("Bank contents", Icon::Jobs))
                drawer = Drawer::Banks;
            if (!events.empty())
                flowChip({p.x + width - 135, p.y + 7}, 85, events[selected], gold);
        }
        SetCursorScreenPos({p.x + width - 32, p.y + 5});
        if (flowTool("action tools", Icon::Plus, "Action tools"))
            OpenPopup("actions");
        RSR_TUT_TARGET("reaudition.mix.action_tools");
        SetNextWindowSize({std::min(GetIO().DisplaySize.x, 460.f), 0});
        if (BeginPopup("actions"))
        {
            flowTools();
            EndPopup();
        }
        SetCursorScreenPos({p.x, p.y + 34});
    }
    if (!flowPage())
    {
        PopStyleVar();
        return;
    }
    if (matrix)
    {
        flowTools();
        if (matrix)
            flow(true);
        PopStyleVar();
        return;
    }
    if (width < 720)
    {
        if (pick("Action tools"))
            OpenPopup("narrow actions");
        SetNextWindowSize({std::min(GetIO().DisplaySize.x, 460.f), 0});
        if (BeginPopup("narrow actions"))
        {
            flowTools();
            EndPopup();
        }
    }
    if (flowPreviewFocus && (clips.empty() || duration <= 0))
        flowPreviewFocus = false;
    if (!flowPreviewFocus || !studioConsole)
    {
        if (width < 900)
        {
            SetNextWindowContentSize({1000, 0});
            BeginChild("scrollable routing", {width, flowGraphHeight()}, 0, ImGuiWindowFlags_HorizontalScrollbar);
            flow(true);
            EndChild();
        }
        else
            flow(true);
    }
    if ((!flowFocus || flowPreviewFocus) && (!clips.empty() || (native.decode && eventPreview)) && duration > 0)
    {
        float space = GetContentRegionAvail().y;
        float height = studioConsole ? 199.f : std::max(160.f, space - 35);
        if (studioConsole && expandedMixer && !buses.empty())
            height = std::clamp(space - 35 - 180, 157.f, 199.f);
        if (studioConsole && flowPreviewFocus)
            height = std::max(240.f, space - 35);
        flowPreview(height);
    }
    if (studioConsole && !buses.empty() && !flowFocus)
        flowShelf();
    PopStyleVar();
}

void flowBrowser()
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto start = GetCursorScreenPos();
    d->AddRectFilled(GetWindowPos(), {GetWindowPos().x + GetWindowWidth(), GetWindowPos().y + 2}, gold);
    float pitch = std::clamp(std::floor((GetWindowHeight() - (studioConsole ? 368 : 232)) / (studioConsole ? 15 : 21)),
                             23.f, 26.f);
    float span = GetContentRegionAvail().x;
    auto tabs = studioConsole ? "Library" : "Banks";
    const char *titles[] = {"Audio", "Events", "Buses", tabs};
    Icon icons[] = {Icon::Wave, Icon::Play, Icon::Sliders, Icon::Jobs};
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ui::push_font_small();
    for (int i = 0; i < 4; ++i)
    {
        if (flowButton(titles[i], {start.x + 3 + i * span / 4, start.y + 2}, span / 4, titles[i], icons[i],
                       i == (studioConsole || flowAudioTab ? 0 : 1)))
        {
            if (i == 3 && !studioConsole)
                drawer = Drawer::Banks;
            else
            {
                left = i;
                flowAudioTab = i == 0;
            }
            search.clear();
        }
    }
    ui::pop_font();
    SetCursorScreenPos({start.x + 2, start.y + 34});
    bool showAdd = IsMouseHoveringRect(start, {start.x + span, start.y + 63});
    SetNextItemWidth(span - 34);
    PushStyleVar(ImGuiStyleVar_FramePadding, {26, 4});
    InputTextWithHint("##filter", "Filter sources and events", &search);
    PopStyleVar();
    ui::draw_icon(d, Icon::Search, {start.x + 15, start.y + 47}, 13, muted);
    SetCursorScreenPos({start.x + span - 31, start.y + 34});
    if (InvisibleButton("add", {26, 26}))
        drawer = Drawer::Project;
    if (showAdd || IsItemFocused())
        flowIcon(d, Icon::Plus, {start.x + span - 18, start.y + 47}, 14, muted);
    else
        d->AddRectFilled({start.x + span - 36, start.y + 34}, {start.x + span - 4, start.y + 60}, dark, 4);
    SetItemTooltip("Add");
    SetCursorScreenPos({start.x, start.y + (pitch < 26 ? 65 : 67)});
    auto row = [&](const String &title, int indent, Icon icon, const String &badge, bool selectedRow = false,
                   int sound = -1, bool disclosure = false, bool open = false) {
        auto pos = GetCursorScreenPos();
        bool clicked = InvisibleButton("row", {span, pitch});
        if (!IsItemVisible())
            return false;
        if (selectedRow || IsItemHovered())
            d->AddRectFilled({pos.x - 7, pos.y}, {pos.x + span + 7, pos.y + pitch},
                             selectedRow ? tint(gold, .15f) : ui::tok().hover);
        if (selectedRow)
            d->AddRectFilled({pos.x - 7, pos.y}, {pos.x - 5, pos.y + pitch}, gold);
        float x = pos.x + 14 + indent * 16;
        if (disclosure || flowSourceTypes.contains(sound))
            ui::draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {x - 5, pos.y + pitch * .5f}, 11,
                          flowFaint);
        if (sound >= 0)
        {
            if (IsItemHovered())
            {
                ui::draw_icon(d, clips[sound].chosen ? Icon::Check : Icon::Plus, {x - 5, pos.y + pitch * .5f}, 13,
                              gold);
                if (GetIO().MousePos.x < x + 5)
                {
                    SetTooltip("Include in lanes and batch");
                    if (clicked)
                    {
                        clips[sound].chosen = !clips[sound].chosen;
                        clicked = false;
                    }
                }
            }
            if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
            {
                SetDragDropPayload("RVSOUND", &sound, sizeof sound);
                EndDragDropSource();
            }
        }
        auto center = ImVec2{x + 14, pos.y + pitch * .5f};
        if (icon == Icon::Folder && !indent)
        {
            d->AddRect({center.x - 5, center.y - 4}, {center.x + 6, center.y + 5}, muted);
            d->AddLine({center.x - 5, center.y - 1}, {center.x + 6, center.y - 1}, muted);
        }
        else
            flowIcon(d, icon, center, 14, selectedRow ? gold : muted);
        ui::push_font_small();
        float bw = badge.empty() ? 0 : CalcTextSize(badge.c_str()).x + 7;
        labelAt(pos, span - 3, pitch, badge, flowFaint, 1);
        ui::pop_font();
        float labelSpace = span + pos.x - x - 28 - bw;
        labelAt({x + 27, pos.y}, labelSpace, pitch, title, ink);
        if (selectedRow && CalcTextSize(title.c_str()).x + 12 < labelSpace)
            d->AddCircleFilled({x + 34 + CalcTextSize(title.c_str()).x, pos.y + pitch * .5f}, 3, gold);
        if (labelSpace < CalcTextSize(title.c_str()).x)
            SetItemTooltip("%s", title.c_str());
        return clicked;
    };
    auto sources = [&](const std::vector<int> &ids, int depth) {
        std::map<String, std::vector<int>> groups;
        if (search.empty())
            for (int i : ids)
            {
                auto key = takeStem(clips[i].name);
                if (!key.empty())
                    groups[key].push_back(i);
            }
        auto sourceRow = [&](int i, int level) {
            auto &it = clips[i];
            PushID(i);
            float seconds = it.end - it.start;
            if (seconds <= 0 && native.overviews.contains(it.asset))
                seconds = native.overviews.at(it.asset).seconds;
            auto badge = seconds > 0 ? number(seconds, "%.2f s") : String{};
            Icon icon = Icon::Wave;
            if (flowSourceTypes.contains(i))
            {
                badge = flowSourceTypes.at(i);
                icon = badge == "Switch" ? Icon::Graph : Icon::Sequence;
            }
            if (row(it.name, level, icon, badge, i == clip && level == depth, i))
            {
                clip = i;
                eventPreview = false;
                if (native.decode)
                    selectBankAudio(preview);
                it.chosen = true;
                tab = 1;
            }
            PopID();
        };
        // Clip the flattened tree, retaining source indices for selection and dragging.
        struct SourceRow
        {
            int index, level;
            bool heading;
        };
        std::vector<SourceRow> visible;
        for (int i : ids)
        {
            if (!search.empty() && !matches(clips[i].name, search))
                continue;
            auto stem = search.empty() ? takeStem(clips[i].name) : String{};
            if (stem.empty() || groups[stem].size() < 2)
            {
                visible.push_back({i, depth, false});
                continue;
            }
            auto &takes = groups[stem];
            if (i != takes.front())
                continue;
            bool current = std::find(takes.begin(), takes.end(), clip) != takes.end();
            visible.push_back({i, depth, true});
            if (sourceGroups.try_emplace(stem, current).first->second)
            {
                auto first = visible.size();
                for (int k : takes)
                    visible.push_back({k, depth + 1, false});
                std::sort(visible.begin() + first, visible.end(),
                          [&](auto &a, auto &b) { return clips[a.index].name < clips[b.index].name; });
            }
        }
        ImGuiListClipper items;
        items.Begin(int(visible.size()), pitch);
        while (items.Step())
            for (int j = items.DisplayStart; j < items.DisplayEnd; ++j)
            {
                auto [i, level, heading] = visible[j];
                if (!heading)
                {
                    sourceRow(i, level);
                    continue;
                }
                auto stem = takeStem(clips[i].name);
                auto &takes = groups[stem];
                auto &open = sourceGroups[stem];
                bool current = std::find(takes.begin(), takes.end(), clip) != takes.end();
                PushID(stem.c_str());
                if (row(stem, depth, Icon::Grid,
                        mode == 'e'   ? "Sequence"
                        : mode == 'w' ? "Switch"
                                      : "Random",
                        current, -1, true, open))
                    open = !open;
                PopID();
            }
    };
    PushID("work unit");
    if (search.empty() && row("Default Work Unit", 0, Icon::Folder, "", false, -1, true, sourcesOpen))
        sourcesOpen = !sourcesOpen;
    PopID();
    if (!search.empty() || sourcesOpen)
    {
        if (flowFolders.empty() || !search.empty())
        {
            std::vector<int> ids;
            for (int i = 0; i < int(clips.size()); ++i)
                ids.push_back(i);
            auto &open = sourceGroups.try_emplace("##flow-bank", true).first->second;
            PushID("bank");
            if (search.empty() && row(bank.empty() ? "Audio sources" : bank, 1, Icon::Folder,
                                      std::to_string(ids.size()), false, -1, true, open))
                open = !open;
            if (open || !search.empty())
                sources(ids, search.empty() ? 2 : 0);
            PopID();
        }
        else
            for (auto &group : flowFolders)
            {
                PushID(group.name.c_str());
                if (row(group.name, 1, Icon::Folder, std::to_string(group.count), false, -1, true, group.open))
                    group.open = !group.open;
                if (group.open)
                    sources(group.members, 2);
                PopID();
            }
    }
    auto heading = [&](const char *name, const String &badge) {
        auto p = GetCursorScreenPos();
        ui::push_font_small();
        float w = badge.empty() ? 0 : CalcTextSize(badge.c_str()).x + 14;
        labelAt({p.x + 8, p.y}, span - w - 9, 34, name, muted);
        if (w)
            flowChip({p.x + span - w - 4, p.y + 7}, w, badge);
        ui::pop_font();
        Dummy({span, 34});
    };
    bool libraryList = studioConsole && !recent.empty() && search.empty();
    heading(libraryList ? "RECENT FROM LIBRARY" : "EVENTS",
            libraryList ? (flowLibrary.empty() ? bank : flowLibrary)
                        : std::to_string(flowEventCount ? flowEventCount : int(events.size())));
    int size = libraryList ? int(recent.size()) : search.empty() ? std::min(6, int(events.size())) : int(events.size());
    PushID("flow events");
    for (int j = 0; j < size; ++j)
    {
        int i = libraryList ? recent[j] : j;
        if (i < 0 || i >= int(events.size()) || !matches(events[i], search))
            continue;
        PushID(i);
        bool clicked;
        auto found = actions.find(i);
        if (libraryList)
        {
            auto p = GetCursorScreenPos();
            clicked = InvisibleButton("event", {span, 38});
            if (IsItemHovered())
                d->AddRectFilled(p, GetItemRectMax(), ui::tok().hover);
            const Clip *sound = nullptr;
            if (IsItemVisible() && found != actions.end() && !found->second.empty())
            {
                auto &name = found->second.front().target;
                for (auto &v : clips)
                    if (v.name == name || takeStem(v.name) == name)
                    {
                        sound = &v;
                        break;
                    }
            }
            if (!sound && i == selected && !clips.empty())
                sound = &previewClip();
            String length;
            if (sound && sound->end > sound->start)
            {
                if (IsItemVisible() && sound->asset != decodedId)
                    requestOverview(sound->asset);
                flowWave(*sound, {p.x + 5, p.y + 8}, 56, 22, .8f, -1, muted,
                         flowExample && i < 7 ? flowExample->recentPeaks[i] : nullptr, 40);
                length = number(sound->end - sound->start, "%.2f s");
            }
            else
                ui::draw_icon(d, Icon::Play, {p.x + 33, p.y + 19}, 14, muted);
            if (flowEventLengths.contains(i))
                length = flowEventLengths.at(i);
            labelAt({p.x + 71, p.y + 1}, span - 74, 19, events[i], ink);
            ui::push_font_small();
            labelAt({p.x + 71, p.y + 18}, span - 74, 17, length, muted);
            ui::pop_font();
            if (IsItemHovered())
                ui::draw_icon(d, Icon::Play, {p.x + span - 14, p.y + 19}, 13, muted);
        }
        else
        {
            auto n = found == actions.end() ? 0 : found->second.size();
            clicked = row(events[i], 1, Icon::Play,
                          flowEventTypes.contains(i) ? flowEventTypes.at(i)
                          : n                        ? std::to_string(n) + (n == 1 ? " action" : " actions")
                                                     : "");
        }
        if (clicked)
        {
            selected = i;
            chooseEvent();
            actionIndex = 0;
            if (eventsDecoded() && !missingEvent)
                selectBankAudio(preview);
            else if (libraryList && !missingEvent && preview)
                play();
            if (!libraryList)
                tab = 0;
        }
        PopID();
    }
    PopID();
    if (!libraryList && !bank.empty() && search.empty())
    {
        heading("BANKS", "");
        auto entry = [&](const FlowBank &info) {
            PushID(info.name.c_str());
            auto p = GetCursorScreenPos();
            if (InvisibleButton("bank details", {span, 46}))
                drawer = Drawer::Banks;
            flowIcon(d, Icon::Jobs, {p.x + 13, p.y + 23}, 16, info.name == bank ? gold : muted);
            labelAt({p.x + 31, p.y + 5}, span - 36, 18, info.name, ink);
            ui::push_font_small();
            float stateWidth = info.state.empty() ? 0 : CalcTextSize(info.state.c_str()).x + 14;
            labelAt({p.x + 31, p.y + 23}, span - 36 - stateWidth, 18, info.description, muted);
            if (stateWidth)
                flowChip({p.x + span - stateWidth, p.y + 13}, stateWidth, info.state,
                         info.name == bank ? green : muted);
            ui::pop_font();
            PopID();
        };
        if (flowBanks.empty())
            entry({bank, std::to_string(events.size()) + " events  " + std::to_string(clips.size()) + " sources",
                   stock ? "Read only" : ""});
        else
            for (auto &info : flowBanks)
                entry(info);
    }
    PopStyleVar();
}
