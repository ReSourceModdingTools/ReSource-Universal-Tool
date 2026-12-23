// The studio lanes and source table use a single line of tabs and compact tools.
static bool laneMenuButton(const char *caption, bool active)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = CalcTextSize(caption).x + 14;
    bool pressed = InvisibleButton(caption, {width, 26});
    if (active || IsItemHovered())
        GetWindowDrawList()->AddRectFilled(p, GetItemRectMax(), active ? tint(gold, .15f) : ui::tok().hover, 4);
    labelAt(p, width, 26, caption, ink, .5f);
    return pressed;
}
static bool laneDropdown(const char *caption, float maxWidth, bool background = true)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = std::min(maxWidth, CalcTextSize(caption).x + 33);
    bool pressed = InvisibleButton(caption, {width, 26});
    auto d = GetWindowDrawList();
    if (background || IsItemHovered())
        d->AddRectFilled(p, GetItemRectMax(), IsItemHovered() ? ui::tok().hover : IM_COL32(11, 11, 12, 255), 4);
    labelAt({p.x + 8, p.y}, width - 30, 26, caption, background ? ink : muted);
    ui::draw_icon(d, Icon::ChevronDown, {p.x + width - 13, p.y + 13}, 11, muted);
    return pressed;
}
void laneTransport()
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto bar = GetWindowPos();
    const float right = bar.x + GetWindowWidth();
    bool playing = (running && !paused) || !laneExample.sources.empty();
    for (int j = 0; j < 3; ++j)
    {
        ImVec2 p{right - 422 + j * 30.f, bar.y + 5};
        SetCursorScreenPos(p);
        const char *hint = j == 0 ? "Stop" : j == 1 ? "Play or pause" : "Loop";
        bool pressed = InvisibleButton(hint, {26, 24});
        bool active = j == 1 ? playing : j == 2 && loop;
        if (active || IsItemHovered())
            d->AddRectFilled(p, GetItemRectMax(), active ? tint(gold, .15f) : ui::tok().hover, 4);
        ImU32 color = active ? gold : muted;
        ImVec2 c{p.x + 13, p.y + 12};
        if (j == 0)
            d->AddRect({c.x - 5, c.y - 5}, {c.x + 5, c.y + 5}, color, 1, 0, 1.4f);
        else if (j == 1 && playing)
            for (float dx : {-3.f, 3.f})
                d->AddLine({c.x + dx, c.y - 5}, {c.x + dx, c.y + 5}, color, 1.5f);
        else if (j == 1)
            ui::draw_icon(d, Icon::Play, c, 15, color);
        else
            for (float dir : {-1.f, 1.f})
            {
                ImVec2 pts[] = {{c.x - dir * 5, c.y - dir},
                                {c.x - dir * 5, c.y - dir * 3},
                                {c.x + dir * 4, c.y - dir * 3},
                                {c.x + dir * 2, c.y - dir * 5}};
                d->AddPolyline(pts, 4, color, 0, 1.5f);
            }
        SetItemTooltip("%s", hint);
        if (pressed)
        {
            if (j == 0)
                stop();
            else if (j == 2)
                loop = !loop;
            else if (running)
                pausePlayback();
            else
                play();
        }
    }
    auto stamp = [](float t) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%02d:%06.3f", int(t / 60), std::fmod(t, 60.f));
        return String(buf);
    };
    float button = CalcTextSize("Generate bank").x + 42;
    float start = right - button - 187;
    ui::push_font_mono();
    float clock = CalcTextSize("00:00.000").x;
    labelAt({start, bar.y}, clock + 1, 34, stamp(cursor), lightGold);
    ui::pop_font();
    ui::push_font_small();
    labelAt({start + clock + 6, bar.y}, 175 - clock - 6, 34, "/ " + stamp(duration), laneFaint);
    ui::pop_font();
    SetCursorScreenPos({right - button - 6, bar.y + 3});
}
static bool laneChip(const String &caption, bool active = false, Icon icon = Icon::None)
{
    using namespace ImGui;
    float extra = icon == Icon::None ? 0.f : 17.f;
    float w = CalcTextSize(caption.c_str()).x + extra + 12;
    auto p = GetCursorScreenPos();
    bool pressed = InvisibleButton(caption.c_str(), {w, 21});
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, GetItemRectMax(),
                     active            ? tint(gold, .16f)
                     : IsItemHovered() ? ui::tok().hover
                                       : IM_COL32(24, 24, 27, 255),
                     11);
    if (extra)
        ui::draw_icon(d, icon == Icon::Magnet ? Icon::Maximize : icon, {p.x + 13, p.y + 10}, 12, active ? gold : muted);
    labelAt({p.x + extra, p.y}, w - extra, 21, caption, active ? lightGold : muted, .5f);
    return pressed;
}
void laneMenu(const char *id = "studio views")
{
    using namespace ImGui;
    bool table = tab == 4;
    const char *names[] = {"Event", "Sound", "Flow", "DSP chains", "Batch"};
    SetNextWindowSize({table ? 270.f : 605.f, 0});
    if (BeginPopup(id))
    {
        for (int i = 0; i < 5; ++i)
            if (MenuItem(names[i], nullptr, i == tab))
                tab = i;
        Separator();
        if (MenuItem("Rack"))
        {
            tab = 3;
            lanes = false;
        }
        if (MenuItem("Lanes"))
        {
            tab = 1;
            lanes = true;
        }
        if (MenuItem("Single"))
        {
            tab = 1;
            lanes = false;
        }
        MenuItem("Mixer", nullptr, &studioConsole);
        MenuItem("Edit clips", nullptr, &eventEditor);
        MenuItem("Inspector", nullptr, &studioDetails);
        MenuItem("Find commands", "F3", &commands);
        MenuItem("Transport and meters", nullptr, &expandedTransport);
        if (table)
        {
            if (MenuItem("Select all"))
                for (auto &item : clips)
                    item.chosen = true;
            MenuItem("Preview before and after", nullptr, &after);
        }
        else
        {
            Separator();
            clipTools();
        }
        EndPopup();
    }
}
// Module menu also keeps the shortcuts available when the tabs do not fit.
void laneTitle()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = CalcTextSize("ReAudition").x + 48;
    if (InvisibleButton("studio menu", {width, 26}))
        OpenPopup("studio views");
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, GetItemRectMax(), tint(gold, IsItemHovered() ? .23f : .15f), 4);
    laneIcon(d, Icon::Wave, {p.x + 14, p.y + 13}, gold);
    ui::draw_icon(d, Icon::ChevronDown, {p.x + width - 13, p.y + 13}, 12, gold);
    labelAt({p.x + 26, p.y}, width - 46, 26, "ReAudition", ink);
    SetItemTooltip("Views, editing tools and transport");
    laneMenu();
}
void laneTabs(float width)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    const bool table = tab == 4, console = !table && studioConsole;
    const char *names[] = {"Event", "Sound", "Flow", "DSP chains", "Batch"};
    const Icon icons[] = {Icon::Play, Icon::Wave, Icon::Graph, Icon::Sliders, Icon::List};
    float x = p.x;
    for (int j = 0; j < (console ? 3 : 4); ++j)
    {
        int i = table && j == 3 ? 4 : j;
        float w = CalcTextSize(names[i]).x + 36;
        if (x + w > p.x + width - 58)
            break;
        SetCursorScreenPos({x, p.y});
        if (InvisibleButton(names[i], {w, 34}))
            tab = i;
        RSR_TUT_CONTROL_N("reaudition.sound.centre.tab.", names[i]);
        bool active = tab == i;
        auto col = active || IsItemHovered() ? ink : muted;
        if (i == 2)
            laneRoutingIcon(d, {x + 16, p.y + 17}, col);
        else if (i == 4)
        {
            for (float dy : {13.f, 17.f, 21.f})
                d->AddLine({x + 11, p.y + dy}, {x + 21, p.y + dy}, col, 1.1f);
        }
        else
            laneIcon(d, icons[i], {x + 16, p.y + 17}, col);
        labelAt({x + 29, p.y}, w - 29, 34, names[i], col);
        if (active)
            d->AddRectFilled({x, p.y + 32}, {x + w, p.y + 34}, gold);
        x += w + 2;
    }
    if (console)
    {
        SetCursorScreenPos({x, p.y + 3});
        if (laneDropdown("More", 78, false))
            OpenPopup("more views");
        laneMenu("more views");
    }
    if (table && width > 830)
    {
        int chosen = int(std::count_if(clips.begin(), clips.end(), [](const Clip &it) { return it.chosen; }));
        String count = std::to_string(chosen) + " sounds selected";
        float length = CalcTextSize(count.c_str()).x + CalcTextSize("Preview before and after").x + 37;
        SetCursorScreenPos({p.x + width - length, p.y + 6});
        if (laneChip(count, chosen > 0))
            for (auto &it : clips)
                it.chosen = true;
        RSR_TUT_CONTROL("reaudition.sound.batch.count");
        SetItemTooltip("Select all");
        next();
        if (laneChip("Preview before and after", after))
            after = !after;
        RSR_TUT_BOOL("reaudition.sound.batch.after", &after);
    }
    else if (!table && width > 640)
    {
        String title = events.empty() ? String{} : events[selected];
        float right = p.x + width - (console ? 38 : 10);
        float titleW = std::min(CalcTextSize(title.c_str()).x, width * .18f);
        labelAt({right - titleW, p.y}, titleW, 34, title, muted, 1);
        if (console)
        {
            SetCursorScreenPos({right + 5, p.y + 4});
            if (ui::icon_button("add action", Icon::Plus, "Add Play action") && !clips.empty())
            {
                auto &list = actions[selected];
                actionIndex = int(list.size());
                list.push_back({"Play", clips[clip].name, cursor * 1000});
                studioDetails = true;
            }
            RSR_TUT_CONTROL("reaudition.sound.lane.add_action");
        }
        else if (width > 900)
        {
            float chips =
                CalcTextSize("Snap grid").x + CalcTextSize("Zero crossings").x + CalcTextSize("Ripple").x + 83;
            SetCursorScreenPos({right - titleW - chips, p.y + 6});
            if (laneChip("Snap grid", snap, Icon::Magnet))
                snap = !snap;
            next();
            if (laneChip("Zero crossings", zero))
                zero = !zero;
            next();
            if (laneChip("Ripple", ripple))
                ripple = !ripple;
        }
    }
    SetCursorScreenPos(p);
    Dummy({width, 31});
}
void laneMixerShelf()
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto p = GetCursorScreenPos();
    p.y -= GetStyle().ItemSpacing.y;
    float right = p.x + GetContentRegionAvail().x;
    d->AddLine(p, {right, p.y}, grid);
    SetCursorScreenPos({p.x + 16, p.y});
    if (InvisibleButton("Mixer", {66, 40}))
        expandedMixer = true;
    ui::draw_icon(d, Icon::ChevronRight, {p.x + 23, p.y + 20}, 13, muted);
    labelAt({p.x + 38, p.y}, 48, 40, "Mixer", muted);
    float x = p.x + 99;
    ui::push_font_small();
    for (int i = 0; i < int(buses.size()); ++i)
    {
        const auto &name = buses[i].first;
        auto title = name.empty() ? "Master" : name.c_str();
        float textWidth = CalcTextSize(title).x;
        if (x + textWidth + 52 > right - 34)
            break;
        PushID(i);
        SetCursorScreenPos({x - 10, p.y});
        if (InvisibleButton("bus", {textWidth + 70, 40}))
        {
            busIndex = i;
            expandedMixer = true;
        }
        float level = std::clamp(meterLevel(name, 0), 0.f, 1.f);
        if (!laneExample.sources.empty() && i == 0)
            level = .78f;
        labelAt({x, p.y}, textWidth, 40, title, IsItemHovered() ? gold : level > 0 ? ink : muted);
        x += textWidth + 8;
        d->AddRectFilled({x, p.y + 18}, {x + 44, p.y + 22}, IM_COL32(27, 27, 30, 255), 2);
        if (level > 0)
        {
            d->PushClipRect({x, p.y + 18}, {x + 44 * level, p.y + 22}, true);
            d->AddRectFilledMultiColor({x, p.y + 18}, {x + 26, p.y + 22}, bronze, gold, gold, bronze);
            d->AddRectFilledMultiColor({x + 26, p.y + 18}, {x + 37, p.y + 22}, gold, lightGold, lightGold, gold);
            d->AddRectFilledMultiColor({x + 37, p.y + 18}, {x + 44, p.y + 22}, lightGold, red, red, lightGold);
            d->PopClipRect();
        }
        x += 72;
        PopID();
    }
    ui::pop_font();
    SetCursorScreenPos({right - 30, p.y + 7});
    if (ui::icon_button("open console", Icon::Maximize, "Open console"))
        mix = true;
}
#include "reaudition_lane_summary.inl"
void laneInspectorRail(float height, float totalWidth)
{
    using namespace ImGui;
    const auto start = GetCursorScreenPos();
    if (totalWidth > 38)
    {
        auto d = GetWindowDrawList();
        d->AddRectFilled(start, {start.x + totalWidth, start.y + height}, IM_COL32(17, 17, 19, 255));
    }
    PushStyleColor(ImGuiCol_ChildBg, IM_COL32(11, 11, 12, 255));
    BeginChild("lane inspector tabs", {38, height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    PopStyleColor();
    const Icon icons[] = {Icon::Sliders, Icon::Graph, Icon::Graph, Icon::Target, Icon::Wave, Icon::Sun, Icon::Project};
    const char *titles[] = {"Properties", "Game parameters", "Routing", "Positioning",
                            "Conversion", "Advanced",        "Bank"};
    for (int i = 0; i < 7; ++i)
    {
        SetCursorPos({3, 6.f + i * 36});
        auto p = GetCursorScreenPos();
        auto d = GetWindowDrawList();
        bool hit = InvisibleButton(titles[i], {32, 34});
        if (IsItemHovered() || i == 0)
            d->AddRectFilled(p, GetItemRectMax(), IsItemHovered() ? ui::tok().hover : IM_COL32(17, 17, 19, 255), 5);
        if (i == 1)
            laneCurveIcon(d, {p.x + 16, p.y + 17}, muted);
        else if (i == 2)
            laneRoutingIcon(d, {p.x + 16, p.y + 17}, muted);
        else if (i == 3)
        {
            d->AddCircle({p.x + 16, p.y + 17}, 6, muted, 24, 1.3f);
            d->AddCircle({p.x + 16, p.y + 17}, 2, muted, 12, 1.3f);
        }
        else if (i == 4 || i == 6)
            laneIcon(d, icons[i], {p.x + 16, p.y + 17}, muted);
        else if (i == 0)
        {
            for (float dir : {-1.f, 1.f})
            {
                float y = p.y + 17 + dir * 4;
                float x = p.x + 16 - dir * 2;
                d->AddLine({p.x + 10, y}, {x - 2, y}, gold, 1.3f);
                d->AddCircle({x, y}, 1.6f, gold);
                d->AddLine({x + 2, y}, {p.x + 22, y}, gold, 1.3f);
            }
        }
        else
            ui::draw_icon(d, icons[i], {p.x + 16, p.y + 17}, 16, i == 0 ? gold : muted);
        SetItemTooltip("%s", titles[i]);
        if (hit)
        {
            if (i == 6)
                drawer = Drawer::Banks;
            else if (i == 1)
            {
                tab = 3;
                curves = true;
                sheet = false;
            }
            else if (i == 0)
                studioDetails = true;
            else
                OpenPopup(titles[i]);
        }
        SetNextWindowSize({300, 0});
        if (BeginPopup(titles[i]))
        {
            ui::section_title(titles[i]);
            if (i == 2 && !buses.empty())
            {
                auto &c = channel();
                InputText("Output", &output);
                InputText("Send", &c.target);
                edit("Send gain", c.send, gainFloorDb, gainCeilDb);
                edit("Route gain", c.route, gainFloorDb, gainCeilDb);
                edit("Path gain", c.current().gain, gainFloorDb, gainCeilDb);
            }
            else if (i == 3)
            {
                toggle("3D emitter", emitter);
                edit("Distance", distance, 0, 1000);
            }
            else if (i == 4)
            {
                toggle("Normalize", normalize);
                InputText("Format", &formatName);
            }
            else if (i == 5 && !clips.empty())
            {
                edit("High-pass Hz", clips[clip].highpass, 0, 24000);
                edit("Slip s", clips[clip].slip, -60, 60);
            }
            else
                TextDisabled("No selection");
            EndPopup();
        }
    }
    EndChild();
    if (totalWidth >= 72)
    {
        SetCursorScreenPos({start.x + 38, start.y});
        BeginChild("Inspector summary", {totalWidth - 38, height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
        laneInspectorSummary();
        EndChild();
    }
}
