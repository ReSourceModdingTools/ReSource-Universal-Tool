/* Parts of the ReInterface page: steel panels, bone and glass sheets on rods, tool plates over a canvas, the plate that
   shows what is selected and its cells. Sizes are in pixels at UI scale 1. Built on plate_ui.inl. */
namespace rui_look
{
using namespace plate;
constexpr ImU32 kCyan = rgb(0x58c4dc), kCyanHover = rgb(0x7ad3e6), kCyanDark = rgb(0x367988), kCyanInk = rgb(0x10262c),
                kFrame = rgb(0x24272b), kTool = rgb(0x2c3035), kToolHover = rgb(0x3b4047), kPanel = rgb(0x2a2d33),
                kField = rgb(0x1d2024), kFieldLine = rgb(0x454a53), kSteelText = rgb(0xeef0f1), kTrack = rgb(0x17191d),
                kBound = rgb(0x0e5b70), kDeep = rgb(0x131417);

/* The page's text size setting also sizes everything painted here. */
struct TextScale
{
    ui::MetricsScope scope;
    explicit TextScale(float factor)
    {
        scope.values().scale *= factor;
    }
};

/* Moves on below a painted row, so that rows laid out by hand still take their room in the window. */
inline void advance(ImVec2 from, ImVec2 size)
{
    ImGui::SetCursorScreenPos({from.x, from.y + size.y});
    ImGui::Dummy({size.x, 0});
}
inline void steel(ImVec2 a, ImVec2 b)
{
    if (b.x > a.x && b.y > a.y)
        gradient(plate_shape(a, b, 0), a, b, 165, {{0, 0x7b8286}, {.4f, 0x5f666b}, {1, 0x474d52}});
}
/* A sheet of cyan glass with its light edge. */
inline void glass(ImVec2 a, ImVec2 b)
{
    const int first = dl()->VtxBuffer.Size;
    gradient(plate_shape(a, b, 0), a, b, 165, {{0, 0xb9ecf6}, {.45f, 0x58c4dc}, {1, 0x367988}});
    for (int v = first; v < dl()->VtxBuffer.Size; ++v)
        dl()->VtxBuffer[v].col = ui::with_alpha(dl()->VtxBuffer[v].col, .72f);
    dl()->AddRect(a, b, rgb(0xd6f6fc), 0, 0, 2 * sc());
}
/* Rectangle with its bottom right corner cut. */
inline Points front_shape(ImVec2 a, ImVec2 b, float cut)
{
    return {a, {b.x, a.y}, {b.x, b.y - cut}, {b.x - cut, b.y}, {a.x, b.y}};
}
inline void rods(ImVec2 a, ImVec2 b)
{
    const float s = sc();
    for (const float x : {a.x + 20 * s, b.x - 26 * s})
    {
        const ImU32 dark = rgb(0x8a6a22);
        dl()->AddRectFilledMultiColor({x, a.y}, {x + 3 * s, b.y}, dark, kGold, kGold, dark);
        dl()->AddRectFilledMultiColor({x + 3 * s, a.y}, {x + 6 * s, b.y}, kGold, dark, dark, kGold);
    }
}

/* Colours of ordinary controls on a dark panel, or on steel. */
class Panel
{
  public:
    explicit Panel(bool onSteel)
    {
        const std::pair<ImGuiCol, ImU32> colors[] = {{ImGuiCol_ChildBg, 0},
                                                     {ImGuiCol_Text, onSteel ? kWhite : kSideText},
                                                     {ImGuiCol_TextDisabled, onSteel ? rgb(0xdde0e2) : kSideDim},
                                                     {ImGuiCol_PopupBg, rgb(0x24272d)},
                                                     {ImGuiCol_Border, onSteel ? kFrame : kFieldLine},
                                                     {ImGuiCol_Separator, onSteel ? rgb(0x33383c) : kFieldLine},
                                                     {ImGuiCol_FrameBg, onSteel ? kTool : kField},
                                                     {ImGuiCol_FrameBgHovered, kToolHover},
                                                     {ImGuiCol_FrameBgActive, kToolHover},
                                                     {ImGuiCol_Button, onSteel ? kTool : rgb(0x33373e)},
                                                     {ImGuiCol_ButtonHovered, rgb(0x424750)},
                                                     {ImGuiCol_ButtonActive, kCyanDark},
                                                     {ImGuiCol_Header, kCyanDark},
                                                     {ImGuiCol_HeaderHovered, rgb(0x58c4dc, 70)},
                                                     {ImGuiCol_HeaderActive, kCyanDark},
                                                     {ImGuiCol_CheckMark, kCyan},
                                                     {ImGuiCol_SliderGrab, kCyan},
                                                     {ImGuiCol_ScrollbarBg, 0}};
        for (const auto &[slot, color] : colors)
            ImGui::PushStyleColor(slot, color);
        count = int(std::size(colors));
    }
    ~Panel()
    {
        ImGui::PopStyleColor(count);
    }
    Panel(const Panel &) = delete;
    Panel &operator=(const Panel &) = delete;

  private:
    int count = 0;
};
/* The ground of a child window about to begin at the cursor; 0 takes the room that is left. */
inline void ground(ImVec2 size, bool onSteel)
{
    const ImVec2 a = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
    const ImVec2 b{a.x + (size.x > 0 ? size.x : room.x), a.y + (size.y > 0 ? size.y : room.y)};
    if (!onSteel)
        return fill(a, b, kPanel);
    steel(a, b);
    fill({b.x - 3 * sc(), a.y}, b, kFrame);
}

inline float icon_text_width(ui::Icon icon, const std::string &label, bool strong)
{
    const float s = sc(), text = label.empty() ? 0 : width(type(strong ? Face::Semi : Face::Body, 19), label);
    if (label.empty())
        return 36 * s;
    return text + (icon == ui::Icon::None ? 28 : 56) * s;
}
struct Tone
{
    ImU32 fill, hover, text;
    bool strong;
};
constexpr Tone kDark{kTool, kToolHover, kWhite, false}, kFlat{0, rgb(0xffffff, 28), kSideText, false},
    kOn{kCyan, kCyanHover, kCyanInk, true};
/* Button with an icon, a name or both. The item it leaves behind is the button itself. */
inline bool tool(const char *id, ui::Icon icon, const std::string &label, ImVec2 p, const Tone &tone, float w = 0,
                 float h = 36, const Points &shape = {})
{
    const float s = sc(), natural = icon_text_width(icon, label, tone.strong);
    if (w <= 0)
        w = natural;
    h *= s;
    const bool hit = area(id, p, {p.x + w, p.y + h});
    const float alpha = ImGui::GetStyle().Alpha * ((ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) ? .5f : 1.f);
    const ImU32 ground = ui::with_alpha(ImGui::IsItemHovered() ? tone.hover : tone.fill, alpha);
    const ImU32 ink = ui::with_alpha(tone.text, alpha);
    if (shape.empty())
        fill(p, {p.x + w, p.y + h}, ground, 5 * s);
    else
        fill(shape, ground);
    float x = p.x + (w - (natural - 28 * s)) * .5f;
    if (label.empty())
        ui::draw_icon(dl(), icon, {p.x + w * .5f, p.y + h * .5f}, 20 * s, ink);
    else
    {
        if (icon != ui::Icon::None)
        {
            ui::draw_icon(dl(), icon, {x + 10 * s, p.y + h * .5f}, 20 * s, ink);
            x += 28 * s;
        }
        text(type(tone.strong ? Face::Semi : Face::Body, 19), {x, p.y}, h, ink, label);
    }
    return hit;
}
inline float check_width(const std::string &label)
{
    return 32 * sc() + width(type(Face::Body, 19), label);
}
/* Check box with its name, 36 pixels high. */
inline bool check(const std::string &label, bool *on, ImVec2 p)
{
    const float s = sc(), h = 36 * s;
    const bool hit = area(label.c_str(), p, {p.x + check_width(label), p.y + h});
    if (hit)
        *on = !*on;
    const float alpha = ImGui::GetStyle().Alpha * ((ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) ? .5f : 1.f);
    const ImVec2 box{p.x, p.y + 6 * s};
    fill(box, at(box, 24, 24), ui::with_alpha(ImGui::IsItemHovered() ? kToolHover : kTrack, alpha), 4 * s);
    if (*on)
        ui::draw_icon(dl(), ui::Icon::Check, at(box, 12, 12), 18 * s, ui::with_alpha(kCyan, alpha));
    text(type(Face::Body, 19), {p.x + 32 * s, p.y}, h, ui::with_alpha(kSteelText, alpha), label);
    return hit;
}

/* Tools on a plate over a canvas. It is a window of its own, so the canvas below does not take its clicks. Tools take
   another row when the canvas is too narrow for one. */
class ToolPlate
{
  public:
    // rightWidth is the width of a plate that stands at the right end of the canvas, from plate_width().
    ToolPlate(const char *id, ImVec2 low, ImVec2 high, float rightWidth = 0)
        : most(high.x - 32 * sc()), open(high.x - low.x > 64 * sc() && high.y - low.y > 64 * sc())
    {
        if (!open)
            return;
        const float s = sc();
        ImGui::SetCursorScreenPos(
            rightWidth > 0 ? ImVec2{std::max(low.x + 16 * s, high.x - 16 * s - rightWidth), low.y + 16 * s} : at(low, 16, 16));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(0x1b1c20, 235));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {4 * s, 4 * s});
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6 * s);
        ImGui::BeginChild(id, {0, 0},
                          ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize |
                              ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        start = pen = ImGui::GetCursorScreenPos();
    }
    ~ToolPlate()
    {
        if (open)
            ImGui::EndChild();
    }
    static float plate_width(std::initializer_list<const char *> labels)
    {
        float w = 4 * sc() + 4 * sc() * float(labels.size());
        for (const char *label : labels)
            w += icon_text_width(ui::Icon::None, label, true);
        return w;
    }
    explicit operator bool() const
    {
        return open;
    }
    bool button(const char *id, ui::Icon icon, const char *label, bool on = false)
    {
        const float w = icon_text_width(icon, label, true); // the same width on and off
        return tool(id, icon, label, place(w), on ? kOn : kFlat, w);
    }
    bool toggle(const char *label, bool *on)
    {
        const float s = sc();
        const ImVec2 p = place(check_width(label) + 20 * s);
        return check(label, on, {p.x + 10 * s, p.y});
    }

  private:
    ImVec2 place(float w)
    {
        const float s = sc();
        if (pen.x > start.x && pen.x + w > most)
            pen = {start.x, pen.y + 40 * s};
        const ImVec2 p = pen;
        pen.x += w + 4 * s;
        return p;
    }
    float most;
    bool open;
    ImVec2 start{}, pen{};
};

/* Heading of a group, with room for a button at its right. Returns where a 36 wide button goes. */
inline ImVec2 heading(const std::string &title, float height = 44)
{
    const float s = sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy({w, height * s});
    text_within(type(Face::Saira, 20), p, height * s, p.x + w, kWhite, title);
    return {p.x + w - 36 * s, p.y + (height - 32) * .5f * s};
}

/* A row of a list on steel: bone, or cyan when chosen. The item left behind is the row; smaller buttons may lie on it. */
struct Row
{
    ImVec2 a, b;
    bool pressed;
};
inline Row row(const char *id, float height, float cut, bool chosen)
{
    const float s = sc();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + ImGui::GetContentRegionAvail().x, a.y + height * s};
    ImGui::PushStyleColor(ImGuiCol_Header, 0);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0);
    const bool pressed = ImGui::Selectable(id, chosen, ImGuiSelectableFlags_AllowOverlap, {b.x - a.x, b.y - a.y});
    ImGui::PopStyleColor(3);
    const auto shape = plate_shape(a, b, cut * s);
    chosen ? fill(shape, kCyan) : bone(shape, a, b);
    if (ImGui::IsItemHovered())
        fill(shape, chosen ? rgb(0xffffff, 40) : rgb(0x58c4dc, 60));
    return {a, b, pressed};
}
/* Name and note of a row, one above the other. */
inline void row_names(const Row &r, float left, float right, const std::string &name, const std::string &note, bool chosen)
{
    const float s = sc(), x = r.a.x + left * s, most = r.b.x - right * s, top = (r.b.y - r.a.y - 42 * s) * .5f;
    text_within(type(Face::Semi, 18), {x, r.a.y + top}, 22 * s, most, chosen ? kCyanInk : kInk, name);
    text_within(type(Face::Body, 16), {x, r.a.y + top + 22 * s}, 20 * s, most, chosen ? rgb(0x173b45) : kInkDim, note);
}
inline bool row_icon(const char *id, const Row &r, float fromRight, ui::Icon icon, bool chosen)
{
    const float s = sc(), mid = (r.a.y + r.b.y) * .5f;
    const ImVec2 a{r.b.x - fromRight * s, mid - 16 * s};
    const bool hit = area(id, a, at(a, 32, 32));
    const float alpha = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) ? .5f : 1.f;
    if (ImGui::IsItemHovered())
        fill(a, at(a, 32, 32), rgb(0x1d1e20, 40), 4 * s);
    ui::draw_icon(dl(), icon, at(a, 16, 16), 20 * s, ui::with_alpha(chosen ? kCyanInk : rgb(0x3f4346), alpha));
    return hit;
}

/* A dark row with a coloured edge and a remove button: an applied effect or a trigger. True when it is removed. */
inline bool effect(const std::string &name, const std::string &detail, ImU32 color, const std::string &help)
{
    const float s = sc(), w = ImGui::GetContentRegionAvail().x, h = 38 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos(), end{p.x + w, p.y + h};
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("effect", {std::max(1.f, w), h});
    tip(help.c_str());
    fill(p, end, kField);
    fill(p, {p.x + 6 * s, end.y}, color);
    const auto fine = type(Face::Body, 16);
    const float detailWidth = width(fine, detail), detailLeft = end.x - 40 * s - detailWidth;
    text(fine, {detailLeft, p.y}, h, kSideDim, detail);
    text_within(type(Face::Body, 19), {p.x + 18 * s, p.y}, h, detailLeft - 8 * s, kSideText, name);
    const ImVec2 cross{end.x - 34 * s, p.y + 5 * s};
    const bool removed = area("x", cross, at(cross, 28, 28));
    ui::draw_icon(dl(), ui::Icon::Close, at(cross, 14, 14), 16 * s, ImGui::IsItemHovered() ? kWhite : kSideDim);
    ImGui::SetCursorScreenPos({p.x, end.y + 4 * s});
    return removed;
}

/* The selection: a bone sheet in front of 2 glass sheets, with a cyan band and ruled cells. Cells hold ordinary
   controls, so typing, dragging and keyboard use stay the same. */
class Sheet
{
  public:
    // picture draws in the box it is given.
    Sheet(const std::string &title, const std::string &note, const std::function<void(ImVec2, ImVec2)> &picture)
        : list(dl())
    {
        const float s = sc();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        full = ImGui::GetContentRegionAvail().x;
        o = at(p, 0, 26);
        w = std::max(1.f, full - 25 * s);
        columns = w >= 300 * s ? 2 : 1;
        split.Split(list, 2);
        split.SetCurrentChannel(list, 1);
        const ImVec2 band{o.x + w, o.y + 72 * s};
        fill(o, band, kCyan);
        float x = o.x + 14 * s;
        if (picture)
        {
            const ImVec2 corner{o.x + 112 * s, band.y};
            fill(Points{o, {corner.x, o.y}, {corner.x - 16 * s, corner.y}, {o.x, corner.y}}, kCyanInk);
            list->PushClipRect(o, {corner.x - 16 * s, corner.y}, true);
            picture(at(o, 4, 4), {corner.x - 20 * s, corner.y - 4 * s});
            list->PopClipRect();
            x = corner.x + 14 * s;
        }
        titleLeft = x;
        name = title;
        about = note;
        y = 72 * s;
    }
    /* Button at the end of the band. */
    bool remove(const char *id)
    {
        const float s = sc();
        titleRight = 60;
        return tool(id, ui::Icon::Trash, {}, {o.x + w - 48 * s, o.y + 18 * s}, {rgb(0x10262c, 51), rgb(0x10262c, 90), kCyanInk, false});
    }
    /* Starts a cell: the next control fills it. note stands beside the label, tail keeps room at the right. */
    void begin(const std::string &label, bool wide, bool number = false, const std::string &note = {}, float tail = 0)
    {
        const float s = sc();
        wide = wide || columns == 1;
        if (wide && half)
            next_row();
        const float cw = wide ? w : std::floor(w * .5f);
        cell = {o.x + (half ? w - cw : 0), o.y + y};
        cellWidth = half ? w - std::floor(w * .5f) : cw;
        if (!half)
            fill(cell, {o.x + w, cell.y + 2 * s}, kInk);
        if (half)
            fill(cell, {cell.x + 2 * s, cell.y + kHeight * s}, kInk);
        const auto fine = type(Face::Body, 16);
        const float left = cell.x + 12 * s, right = cell.x + cellWidth - 8 * s;
        text_within(fine, {left, cell.y + 4 * s}, 20 * s, right, kInkDim, label);
        if (!note.empty())
            text_within(fine, {left + width(fine, label) + 8 * s, cell.y + 4 * s}, 20 * s, right, kBound, note);
        ImGui::SetCursorScreenPos({left, cell.y + 24 * s});
        ImGui::SetNextItemWidth(std::max(1.f, right - left - tail));
        push(number);
        fullRow = wide;
    }
    /* Ends the control; what follows is drawn with the page's own colours until end(). */
    void release()
    {
        if (!pushed)
            return;
        ImGui::PopFont();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(9);
        pushed = false;
    }
    /* Room from the cursor to the end of the cell, less a tail. */
    float rest(float tail) const
    {
        return std::max(1.f, cell.x + cellWidth - 8 * sc() - tail - ImGui::GetCursorScreenPos().x);
    }
    /* The most room a tail may take. */
    float most_tail() const
    {
        return w / float(columns) * .4f;
    }
    /* Where a control of the given width goes at the right end of the cell. */
    void tail(float itemWidth)
    {
        ImGui::SetCursorScreenPos({cell.x + cellWidth - 8 * sc() - itemWidth, cell.y + 24 * sc()});
    }
    void end()
    {
        release();
        if (fullRow || half)
            next_row();
        else
            half = true;
    }
    /* The colours of a cell again, for a second control in it. */
    void push(bool number)
    {
        const auto font = type(number ? Face::Saira : Face::Semi, number ? 21.f : 19.f);
        ImGui::PushFont(font.font, font.size);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, std::max(0.f, (26 * sc() - font.size) * .5f)});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 0});
        const std::pair<ImGuiCol, ImU32> colors[] = {
            {ImGuiCol_Text, kInk},          {ImGuiCol_FrameBg, 0},
            {ImGuiCol_FrameBgHovered, rgb(0x58c4dc, 60)}, {ImGuiCol_FrameBgActive, rgb(0x58c4dc, 90)},
            {ImGuiCol_Button, 0},           {ImGuiCol_ButtonHovered, rgb(0x1d1e20, 30)},
            {ImGuiCol_ButtonActive, rgb(0x1d1e20, 60)},   {ImGuiCol_InputTextCursor, kInk},
            {ImGuiCol_TextSelectedBg, rgb(0x58c4dc, 150)}};
        for (const auto &[slot, color] : colors)
            ImGui::PushStyleColor(slot, color);
        pushed = true;
    }
    void finish()
    {
        const float s = sc();
        if (half)
            next_row();
        const float room = o.x + w - titleRight * s;
        text_within(type(Face::Saira, 22), {titleLeft, o.y + 11 * s}, 26 * s, room, kCyanInk, name);
        text_within(type(Face::Body, 16), {titleLeft, o.y + 38 * s}, 22 * s, room, kCyanInk, about);
        split.SetCurrentChannel(list, 0);
        const ImVec2 b{o.x + w, o.y + y};
        glass(at(o, 24, -24), at(b, 24, -24));
        glass(at(o, 12, -12), at(b, 12, -12));
        for (const float e : {5.f, 3.f, 1.f})
            fill(front_shape(at(o, -e, 4 - e), at(b, e, 4 + e), 16 * s), IM_COL32(0, 0, 0, 26));
        gradient(front_shape(o, b, 16 * s), o, b, 170, {{0, 0xf1ede1}, {.4f, 0xe6e1d3}, {1, 0xbdb8aa}});
        split.Merge(list);
        ImGui::SetCursorScreenPos({o.x, b.y});
        ImGui::Dummy({full, 6 * s});
    }

  private:
    static constexpr float kHeight = 54;
    void next_row()
    {
        half = false;
        y += kHeight * sc();
    }
    ImDrawList *list;
    ImDrawListSplitter split;
    ImVec2 o{}, cell{};
    std::string name, about;
    float full = 0, w = 0, y = 0, cellWidth = 0, titleLeft = 0, titleRight = 14;
    int columns = 2;
    bool half = false, fullRow = false, pushed = false;
};
/* A menu opened from a cell has the page's colours, not the cell's. */
class MenuColors
{
  public:
    MenuColors()
    {
        const auto font = type(Face::Body, 19);
        ImGui::PushFont(font.font, font.size);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 6 * sc()});
        ImGui::PushStyleColor(ImGuiCol_Text, kSideText);
    }
    ~MenuColors()
    {
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::PopFont();
    }
};
} // namespace rui_look
