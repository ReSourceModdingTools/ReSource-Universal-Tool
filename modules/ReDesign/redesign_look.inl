/* The look the 3 tabs of ReDesign share: steel columns and bench, flat dark rows and cards, painted tickets and headings. Included
   inside rsr::universal_internal by the translation unit of each tab, after foundation/plate_ui.inl. Sizes are pixels at
   UI scale 1. */
namespace look
{
using namespace plate;
constexpr ImU32 kInkOnAccent = rgb(0x2a0c1a), kDimOnAccent = rgb(0x4a1c30), kAside = rgb(0x2a2d33),
                kDark = rgb(0x2c3035), kEdge = rgb(0x24272b), kSteelDim = rgb(0xe3e6e8),
                kPanel = rgb(0x1d2024), kPanelText = rgb(0xe2e4e8), kPanelDim = rgb(0xa1a8b4);
inline ImU32 accent()
{
    return ui::module_info(ui::Module::ReDesign).color;
}
inline void steel(ImVec2 a, ImVec2 b)
{
    gradient(plate_shape(a, b, 0), a, b, 165, {{0, 0x7b8286}, {.4f, 0x5f666b}, {1, 0x474d52}});
}
/* A column or bench of the page. End it with ImGui::EndChild. */
inline void begin_area(const char *id, ImVec2 size, bool metal, float side = 16, bool scroll = false)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, metal ? IM_COL32_BLACK_TRANS : kAside);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {side * sc(), 14 * sc()});
    ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding,
                      scroll ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (metal)
    {
        const ImVec2 a = ImGui::GetWindowPos(), b{a.x + size.x, a.y + size.y};
        dl()->PushClipRect(a, b);
        steel(a, b);
        dl()->PopClipRect();
    }
}
inline void heading(const std::string &label, const std::string &right = {}, bool metal = false)
{
    const float line = 30 * sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const auto note = type(Face::Body, 16);
    const float rightW = right.empty() ? 0 : width(note, right);
    text_within(type(Face::Saira, 21), p, line, p.x + w - rightW - 8 * sc(), kWhite, label);
    if (rightW > 0)
        text(note, {p.x + w - rightW, p.y}, line, metal ? kSteelDim : kSideDim, right);
    ImGui::Dummy({w, line});
}
/* Bone head with the kind of thing and a short fact, painted band with its name. `picture` draws into a box of
   `pictureH` between the two. */
template <class Picture>
inline void ticket(const std::string &head, const std::string &fact, const std::string &name, float pictureH,
                   Picture &&picture)
{
    const float s = sc(), w = ImGui::GetContentRegionAvail().x, headH = 38 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const auto title = type(Face::Saira, 23), label = type(Face::Saira, 18);
    const auto lines = wrap(title, name, w - 32 * s, true);
    const float band = std::max(68 * s, 27 * s * float(lines.size()) + 24 * s);
    const ImVec2 m{a.x, a.y + headH}, n{a.x, m.y + pictureH * s}, b{a.x + w, n.y + band};
    shadow(a, b, 20 * s);
    bone(plate_shape(a, {b.x, m.y}, 20 * s), a, {b.x, m.y});
    const float factW = width(label, fact);
    text(label, {b.x - 32 * s - factW, a.y}, headH, kInk, fact);
    text_within(label, at(a, 16, 0), headH, b.x - 44 * s - factW, kInk, head);
    if (pictureH > 0)
    {
        fill(m, {b.x, n.y}, kDark);
        picture(m, ImVec2{b.x, n.y});
    }
    fill(n, b, accent());
    const float top = n.y + (band - 27 * s * float(lines.size())) * .5f;
    for (size_t i = 0; i < lines.size(); ++i)
        text(title, {a.x + 16 * s, top + 27 * s * float(i)}, 27 * s, kInkOnAccent, lines[i]);
    ImGui::Dummy({w, b.y - a.y + 4 * s});
}
inline void ticket(const std::string &head, const std::string &fact, const std::string &name)
{
    ticket(head, fact, name, 0, [](ImVec2, ImVec2) {});
}
/* How high row() is with these texts: `height` or more, so that a long name stands whole on several lines. */
inline float row_height(const std::string &name, const std::string &note, float w, float height)
{
    const float s = sc(), room = w - height * s - 20 * s;
    const auto lines = wrap(type(Face::Body, 18), name, room, true).size() +
                       (note.empty() ? 0 : wrap(type(Face::Body, 16), note, room, true).size());
    return std::max(height * s, 22 * s * float(lines) + 20 * s);
}
/* A flat dark row with a picture, a name and a note in light text, each on as many lines as it needs; the accent when it is
   the selected one. It is 1 item, so the caller can ask ImGui about it and hang drag and drop on it. */
template <class Picture>
inline bool row(const char *id, const std::string &name, const std::string &note, bool selected, float height,
                Picture &&picture)
{
    const float s = sc(), side = height * s, w = ImGui::GetContentRegionAvail().x, room = w - side - 20 * s,
                h = row_height(name, note, w, height);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + h};
    const bool hit = area(id, a, b);
    const bool hovered = ImGui::IsItemHovered();
    fill(a, b, selected ? accent() : kPanel);
    fill(a, {a.x + side, b.y}, kDark);
    const ImVec2 p{a.x, a.y + std::round((h - side) * .5f)};
    picture(p, ImVec2{p.x + side, p.y + side});
    const auto body = type(Face::Body, 18), under = type(Face::Body, 16);
    const auto names = wrap(body, name, room, true), notes = wrap(under, note, room, true);
    const float x = a.x + side + 12 * s;
    float y = a.y + (h - 22 * s * float(names.size() + notes.size())) * .5f;
    for (const auto &line : names)
        text(body, {x, y}, 22 * s, selected ? kInkOnAccent : kPanelText, line), y += 22 * s;
    for (const auto &line : notes)
        text(under, {x, y}, 22 * s, selected ? kDimOnAccent : kPanelDim, line), y += 22 * s;
    if (hovered)
        dl()->AddRect(a, b, rgb(0xffffff, 150), 0, 0, 2 * s);
    return hit;
}
/* A list of row()s of different heights that draws only the ones in view. `version` changes with the list. */
struct Rows
{
    std::vector<float> tops; // and the end of the list
    std::uint64_t version = 0;
    float width = 0, scale = 0;
    template <class Text, class Draw>
    void draw(size_t count, std::uint64_t now, float height, float gap, Text &&texts, Draw &&each)
    {
        const float w = ImGui::GetContentRegionAvail().x;
        if (tops.size() != count + 1 || version != now || width != w || scale != sc())
        {
            version = now, width = w, scale = sc();
            tops.assign(1, 0.f);
            for (size_t i = 0; i < count; ++i)
            {
                const auto [name, note] = texts(i);
                tops.push_back(tops.back() + row_height(name, note, w, height) + gap);
            }
        }
        const ImVec2 start = ImGui::GetCursorPos();
        const float from = ImGui::GetScrollY() - start.y, to = from + ImGui::GetWindowHeight();
        size_t i = size_t(std::upper_bound(tops.begin(), tops.end(), from) - tops.begin());
        for (i = i ? i - 1 : 0; i < count && tops[i] < to; ++i)
        {
            ImGui::SetCursorPos({start.x, start.y + tops[i]});
            each(i);
        }
        ImGui::SetCursorPos(start);
        ImGui::Dummy({1, std::max(0.f, tops.back() - gap)});
    }
};
/* A picture above a flat dark strip with its name and a short fact at the right; the strip takes the accent and the card
   a white outline when it is the selected one. It is 1 item, like row(). */
template <class Picture>
inline bool card(const char *id, const std::string &name, const std::string &fact, bool selected, ImVec2 size,
                 Picture &&picture)
{
    const float s = sc();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + size.x, a.y + size.y}, m{a.x, b.y - 36 * s};
    const bool hit = area(id, a, b);
    const bool hovered = ImGui::IsItemHovered();
    fill(a, {b.x, m.y}, kDark);
    picture(a, ImVec2{b.x, m.y});
    fill(m, b, selected ? accent() : kPanel);
    const auto title = type(Face::Saira, 17), note = type(Face::Body, 16);
    const float factW = fact.empty() ? 0 : width(note, fact) + 8 * s;
    text_within(title, {a.x + 10 * s, m.y}, 36 * s, b.x - 8 * s - factW, selected ? kInkOnAccent : kPanelText, name);
    if (factW > 0)
        text(note, {b.x - factW, m.y}, 36 * s, selected ? kDimOnAccent : kPanelDim, fact);
    if (selected)
        dl()->AddRect(a, b, kWhite, 0, 0, 3 * s);
    else if (hovered)
        dl()->AddRect(a, b, rgb(0xffffff, 150), 0, 0, 2 * s);
    return hit;
}
/* A label at the left and room for a control of `w` at the right of the same line. */
inline void field(const char *label, float w)
{
    const float left = ImGui::GetCursorPosX(), all = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(left + std::max(0.f, all - w * sc()));
    ImGui::SetNextItemWidth(-1);
}
inline bool toggle(const char *label, bool *on)
{
    const float left = ImGui::GetCursorPosX(), all = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(left + std::max(0.f, all - ui::toggle_switch_width()));
    return ui::toggle_switch(label, on);
}
/* Width of 1 of n buttons that share the line. */
inline float share(int n)
{
    return std::floor((ImGui::GetContentRegionAvail().x - float(n - 1) * ImGui::GetStyle().ItemSpacing.x) / float(n));
}
} // namespace look
