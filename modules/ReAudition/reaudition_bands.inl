static void glyph(ImVec2 p, int type, ImU32 col)
{
    auto d = ImGui::GetWindowDrawList();
    for (int i = -10; i <= 10; i++)
    {
        float x = i * .1f;
        float y = type == 0   ? 4 - 9 * std::exp(-13 * x * x)
                  : type == 3 ? 6 - 11 * std::exp(-4 * x * x)
                              : std::clamp((type == 1 ? -x : x) * 12, -4.f, 5.f);
        d->PathLineTo({p.x + i, p.y + y});
    }
    d->PathStroke(col, 0, 1.8f);
}
void bandTypes(Band &b)
{
    using namespace ImGui;
    AlignTextToFramePadding();
    TextDisabled("Type");
    for (int i = 0; i < 4; i++)
    {
        next();
        PushID(i);
        auto p = GetCursorScreenPos();
        if (InvisibleButton("type", {33, 26}))
            b.type = i;
        auto d = GetWindowDrawList();
        if (i == b.type || IsItemHovered())
            d->AddRectFilled(p, GetItemRectMax(), i == b.type ? accent() : grid, 4);
        glyph({p.x + 16, p.y + 13}, i, i == b.type ? dark : ink);
        SetItemTooltip("%s", filters[i]);
        PopID();
    }
}
void eqPanel(Effect &e)
{
    using namespace ImGui;
    auto &bands = e.curve().bands;
    int n = int(bands.size());
    band = std::clamp(band, 0, n - 1);
    float w = GetContentRegionAvail().x;
    int cols = std::min(n, std::max(1, int(w / 96)));
    int rows = (n + cols - 1) / cols;
    cols = (n + rows - 1) / rows;
    bool dense = GetContentRegionAvail().y < 350 + 98 * rows;
    float h = std::max(dense ? 128.f : 158.f, GetContentRegionAvail().y - (dense ? 72 : 98) * rows - 8);
    int group = n <= int(w * .32f / 32) ? n : cols;
    int first = (band / group) * group;
    int count = std::min(group, n - first);
    float rail = std::min(w * .32f, count * 42.f);
    BeginChild("response", {w - rail - 5, h});
    const char *names[] = {"SUB", "BASS", "LOW MID", "MID", "PRESENCE", "TREBLE"};
    bool showNotes = notes && h > 225;
    if (showNotes)
    {
        auto top = GetCursorScreenPos();
        for (int i = 1; i <= 9; ++i)
        {
            float x = xAt(16.3516f * std::exp2(float(i))) * GetContentRegionAvail().x;
            labelAt({top.x + x - 18, top.y}, 36, 18, "C" + std::to_string(i), ui::tok().faint, .5f);
        }
        Dummy({1, 18});
    }
    float cell = GetContentRegionAvail().x / 6;
    auto p = GetCursorScreenPos();
    for (int i = 0; i < 6; i++)
        labelAt({p.x + cell * i, p.y}, cell, 20, names[i], ui::tok().dim, .5f);
    Dummy({1, 20});
    plot(e, h - (showNotes ? 49 : 26));
    RSR_TUT_TARGET_WINDOW("reaudition.mix.eq_graph");
    EndChild();
    next();
    BeginChild("levels", {0, h});
    float step = std::max(1.f, std::floor((rail - 1) / count));
    float travel = h - 69;
    for (int i = first; i < first + count; i++)
    {
        PushID(i);
        if (i != first)
            SameLine(0, 0);
        auto &b = bands[i];
        auto color = hue(i);
        BeginGroup();
        auto a = GetCursorScreenPos();
        glyph({a.x + step * .5f, a.y + 10}, b.type, color);
        Dummy({step, 16});
        if (b.type ? fader(b.hz, 20, 24000, step, travel, color, true)
                   : fader(b.gain, gainFloorDb, gainCeilDb, step, travel, color, false, true))
            band = i;
        auto v = GetCursorScreenPos();
        labelAt(v, step, 17, b.type ? "fixed" : number(b.gain, "%+.1f"), color, .5f);
        auto d = GetWindowDrawList();
        d->AddCircleFilled({v.x + step * .5f, v.y + 30}, 10, color);
        labelAt({v.x, v.y + 20}, step, 20, std::to_string(i + 1), dark, .5f);
        if (InvisibleButton("band", {step, 41}))
            band = i;
        EndGroup();
        PopID();
    }
    EndChild();
    RSR_TUT_TARGET_RECT("reaudition.mix.eq_rows", GetCursorScreenPos(),
                        ImVec2(GetCursorScreenPos().x + w, GetWindowPos().y + GetWindowHeight()));
    float bw = std::max(1.f, std::floor((w - 4 * (cols - 1)) / cols));
    for (int i = 0; i < n; i++)
    {
        PushID(i);
        if (i % cols)
            SameLine(0, 4);
        auto &b = bands[i];
        auto color = hue(i);
        BeginGroup();
        auto a = GetCursorScreenPos();
        auto d = GetWindowDrawList();
        if (InvisibleButton("select", {bw, 22}))
            band = i;
        d->AddLine(a, {a.x + bw, a.y}, i == band ? accent() : grid, 2);
        d->AddLine(a, {a.x, a.y + (dense ? 66 : 91)}, grid);
        if (i == band || IsItemHovered())
            d->AddRectFilled(a, GetItemRectMax(), tint(color, .12f));
        glyph({a.x + 15, a.y + 12}, b.type, color);
        labelAt({a.x + 29, a.y}, bw - 29, 23, std::to_string(i + 1) + " " + (b.type ? filters[b.type] : "Peak"), ink);
        bool pair = b.type == 0 || b.type == 3;
        float kw = pair ? bw * .5f : bw;
        if (knob("Frequency", b.hz, 20, 24000, kw, color, dense ? nullptr : "Hz", true))
            band = i;
        if (pair)
        {
            SameLine(0, 0);
            if (b.type ? knob("Width", b.width, 1, 24000, kw, color, dense ? nullptr : "Width", true)
                       : knob("Q", b.q, .01f, 1, kw, color, dense ? nullptr : "Q"))
                band = i;
        }
        EndGroup();
        PopID();
    }
}
static ImU32 effectColor(const String &name)
{
    if (name == "EQ")
        return gold;
    if (name == "Gate" || name == "Lowpass")
        return green;
    if (name == "Compress" || name == "GainBlock")
        return hue(1);
    if (name == "Waveshaper")
        return red;
    if (name == "Reverb" || name == "Chorus")
        return hue(3);
    return blue;
}
void card(Effect &fx, int k, int i, float width, bool compactCard, float fullHeight = 170)
{
    using namespace ImGui;
    auto &c = channel();
    bool selectedCard = k == c.lane && i == c.slot;
    auto color = effectColor(fx.name);
    auto a = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    float height = compactCard ? 80.f : fullHeight;
    d->AddRectFilled(a, {a.x + width, a.y + height}, IM_COL32(19, 19, 21, 255), 7);
    d->AddRectFilled(a, {a.x + width, a.y + 28}, tint(color, .14f), 7, ImDrawFlags_RoundCornersTop);
    d->AddRect(a, {a.x + width, a.y + height}, selectedCard ? accent() : grid, 7, 0, selectedCard ? 2.f : 1.f);
    PushStyleColor(ImGuiCol_ChildBg, ImU32(0));
    BeginChild("card", {width, height}, 0, ImGuiWindowFlags_NoScrollbar);
    PopStyleColor();
    if (InvisibleButton("enable", {24, 28}))
        fx.bypass = !fx.bypass;
    d->AddRectFilled({a.x + 6, a.y + 7}, {a.x + 20, a.y + 21}, fx.bypass ? grid : color, 3);
    if (!fx.bypass)
        ui::draw_icon(d, Icon::Check, {a.x + 13, a.y + 14}, 13, dark);
    SameLine(0, 0);
    if (InvisibleButton("name", {std::max(1.f, width - 24), 28}))
    {
        c.lane = k;
        c.slot = i;
    }
    labelAt({a.x + 25, a.y}, width - 28, 28, fx.name, fx.bypass ? ui::tok().dim : ink);
    if (width > 135)
    {
        String tag = fx.name == "EQ" ? std::to_string(fx.curve().bands.size()) + " bands" : fx.name;
        float free = width - 37 - CalcTextSize(fx.name.c_str()).x;
        if (CalcTextSize(tag.c_str()).x <= free)
            labelAt({a.x + width - free - 8, a.y}, free, 28, tag, tint(color, .75f), 1);
    }
    SetItemTooltip("%s", fx.name.c_str());
    if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
    {
        int pair[] = {k, i};
        SetDragDropPayload("RVMOVE", pair, sizeof pair);
        EndDragDropSource();
    }
    SetCursorPos({5, 32});
    bool horizontal = !compactCard && height < 145;
    float graph = horizontal ? height - 36 : compactCard ? 43.f : height - 106;
    float offset = horizontal ? std::floor(width * .46f) : 0.f;
    BeginChild("preview", {horizontal ? offset - 8 : width - 10, graph});
    plot(fx, graph, true);
    if (IsItemClicked())
    {
        c.lane = k;
        c.slot = i;
    }
    EndChild();
    if (!compactCard && (fx.name == "EQ" || !fx.params.empty()))
    {
        SetCursorPos({offset, std::max(30.f, height - 70)});
        a.x += offset;
        width -= offset;
        if (fx.name == "EQ")
        {
            dial({a.x + width / 2, a.y + height - 54}, float(fx.curve().bands.size()) / 12, color);
            labelAt({a.x, a.y + height - 39}, width, 17, std::to_string(fx.curve().bands.size()), ink, .5f);
            labelAt({a.x, a.y + height - 22}, width, 18, "Bands", ui::tok().dim, .5f);
            if (InvisibleButton("bands", {std::max(1.f, width), 66}))
            {
                c.lane = k;
                c.slot = i;
            }
        }
        int limit = horizontal ? 2 : fx.name == "Gate" ? (width > 200 ? 2 : 1) : fx.name == "Compress" ? 3 : 2;
        int count = std::min({int(fx.params.size()), int(width / 52), limit});
        for (int j = 0; j < count; j++)
        {
            int index = fx.name == "Gate" && j == 1 && fx.params.size() > 4 ? 4 : j;
            auto &param = fx.params[index];
            if (j)
                SameLine(0, 0);
            String caption = param.name;
            if (auto space = caption.find(' '); space != String::npos)
                caption.resize(space);
            if (caption == "Hysteresis")
                caption = "Hyst";
            if (caption == "Threshold")
                caption = "Thresh";
            if (caption == "Feedback")
                caption = "Feed";
            if (caption == "Midpoint")
                caption = "Mid";
            if (knob(param.name, param.value, param.lo, param.hi, width / count, color, caption.c_str()))
            {
                c.lane = k;
                c.slot = i;
            }
        }
    }
    EndChild();
}
