// The violet kit of the ReShader pages, built on plate_ui.inl: steel and dark panels, tool buttons, segments, sliders with
// a value box, the ticket of what is selected, dashed slots and the status strip. Sizes are in pixels at UI scale 1.
namespace reshader_look
{
using namespace plate;
constexpr ImU32 kAccent = rgb(0xb07cff), kAccentHover = rgb(0xc49cff), kAccentDark = rgb(0x6a4a99),
                kAccentInk = rgb(0x1a0f2c), kFrame = rgb(0x24272b), kTool = rgb(0x2c3035), kToolHover = rgb(0x3b4047),
                kPanel = rgb(0x2a2d33), kField = rgb(0x1d2024), kFieldLine = rgb(0x454a53), kSteelText = rgb(0xeef0f1),
                kTrack = rgb(0x17191d);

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
                                                     {ImGuiCol_ButtonActive, kAccentDark},
                                                     {ImGuiCol_Header, kAccentDark},
                                                     {ImGuiCol_HeaderHovered, rgb(0xb07cff, 70)},
                                                     {ImGuiCol_HeaderActive, kAccentDark},
                                                     {ImGuiCol_CheckMark, kAccent},
                                                     {ImGuiCol_SliderGrab, kAccent},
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
    kOn{kAccent, kAccentHover, kAccentInk, true};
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
        ui::draw_icon(dl(), ui::Icon::Check, at(box, 12, 12), 18 * s, ui::with_alpha(kAccent, alpha));
    text(type(Face::Body, 19), {p.x + 32 * s, p.y}, h, ui::with_alpha(kSteelText, alpha), label);
    return hit;
}

/* Heading of a group, with room for a button at its right. Returns where a 36 wide button goes. */
inline ImVec2 heading(const std::string &title, float height = 44)
{
    const float s = sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy({w, height * s});
    text_within(type(Face::Saira, 20), p, height * s, p.x + w, kWhite, title);
    return {p.x + w - 36 * s, p.y + (height - 32) * .5f * s};
}


/* Choices side by side on a dark ground, the chosen one filled. Leaves the group as the last item. */
inline float segments_width(std::initializer_list<const char *> labels)
{
    float w = 0;
    for (const char *label : labels)
        w += icon_text_width(ui::Icon::None, label, true);
    return w;
}
inline bool segments(const char *id, int *value, std::initializer_list<const char *> labels, ImVec2 p, float h = 32)
{
    const float s = sc(), w = segments_width(labels);
    bool changed = false;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    fill(p, {p.x + w, p.y + h * s}, rgb(0x16181c, 235), 5 * s);
    float x = p.x;
    int i = 0;
    for (const char *label : labels)
    {
        const float each = icon_text_width(ui::Icon::None, label, true); // the same width on and off
        if (tool(label, ui::Icon::None, label, {x, p.y}, i == *value ? kOn : kFlat, each, h) && *value != i)
        {
            *value = i;
            changed = true;
        }
        x += each;
        ++i;
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}
/* On and off switch, 40 by 18. */
inline bool power(const char *id, bool *on, ImVec2 p)
{
    const float s = sc();
    const ImVec2 b = at(p, 40, 18);
    const bool hit = area(id, p, b);
    if (hit)
        *on = !*on;
    fill(p, b, kInk, 2 * s);
    if (ImGui::IsItemHovered())
        fill(p, b, rgb(0xffffff, 30), 2 * s);
    const ImVec2 k = at(p, *on ? 20.f : 2.f, 2);
    fill(k, at(k, 18, 14), *on ? kAccent : rgb(0x9a9d9f), 2 * s);
    return hit;
}
/* Track with a bone handle over the width given; the value keeps inside low and high. */
inline bool track(const char *id, float *v, float low, float high, float w, float h = 32)
{
    const float s = sc(), knob = 9 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos(), b{p.x + std::max(4 * knob, w), p.y + h * s};
    ImGui::InvisibleButton(id, {b.x - p.x, b.y - p.y});
    const float room = b.x - p.x - knob;
    bool changed = false;
    if (ImGui::IsItemActive() && high > low)
    {
        const float t = std::clamp((ImGui::GetIO().MousePos.x - p.x - knob * .5f) / room, 0.f, 1.f);
        const float next = low + (high - low) * t;
        changed = next != *v;
        *v = next;
    }
    const float t = high > low ? std::clamp((*v - low) / (high - low), 0.f, 1.f) : 0.f;
    const float alpha = ImGui::GetStyle().Alpha * ((ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) ? .5f : 1.f);
    const float x = p.x + room * t, mid = (p.y + b.y) * .5f;
    fill({p.x, mid - 2 * s}, {b.x, mid + 2 * s}, ui::with_alpha(kTrack, alpha));
    fill({p.x, mid - 2 * s}, {x + knob * .5f, mid + 2 * s}, ui::with_alpha(kAccent, alpha));
    fill({x, mid - 9 * s}, {x + knob, mid + 9 * s}, ui::with_alpha(ImGui::IsItemHovered() || ImGui::IsItemActive() ? kWhite : kBone, alpha),
         2 * s);
    return changed;
}
/* Name of a setting at the left; the control follows on the same line. */
inline void label(const std::string &name, float room, ImU32 color = kSideText, float h = 32)
{
    const float s = sc();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy({room, h * s});
    text_within(type(Face::Body, 19), p, h * s, p.x + room - 8 * s, color, name);
    if (ImGui::IsItemHovered() && width(type(Face::Body, 19), name) > room - 8 * s)
        ImGui::SetTooltip("%s", name.c_str());
    ImGui::SameLine(0, 0);
}
/* Bone strip and painted band with the number and name of what is selected. */
inline void ticket(const std::string &strip, const std::string &state, const std::string &number, const std::string &name)
{
    const float s = sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos(), b{p.x + w, p.y + 36 * s}, c{b.x, b.y + 76 * s};
    shadow(p, c, 18 * s);
    bone(plate_shape(p, b, 18 * s), p, b);
    const auto note = type(Face::Semi, 17);
    const float stateW = width(note, state);
    text_within(note, {p.x + 16 * s, p.y}, 36 * s, b.x - 48 * s - stateW, kInk, strip);
    text(note, {b.x - 32 * s - stateW, p.y}, 36 * s, kInk, state);
    fill({p.x, b.y}, c, kAccent);
    float x = p.x + 16 * s;
    if (!number.empty())
    {
        const auto big = type(Face::Stencil, 44);
        text(big, {x, b.y}, 76 * s, kAccentInk, number);
        x += width(big, number) + 14 * s;
    }
    const auto title = type(Face::Saira, 25);
    text_within(title, {x, b.y}, 76 * s, c.x - 12 * s, kAccentInk, name);
    ImGui::Dummy({w, c.y - p.y + 8 * s});
}
/* An empty place to fill: dashed outline, plus sign and what goes there. */
inline bool slot(const char *id, const std::string &name, ImVec2 a, ImVec2 b)
{
    const float s = sc();
    const bool hit = area(id, a, b);
    const bool over = ImGui::IsItemHovered();
    fill(a, b, rgb(0x16181c, over ? 90 : 40));
    const ImU32 c = rgb(0xeef0f1, over ? 255 : 170);
    const auto dashes = [&](ImVec2 p, ImVec2 q) {
        const float length = std::max(1.f, std::hypot(q.x - p.x, q.y - p.y)), step = 10 * s;
        const ImVec2 d{(q.x - p.x) / length, (q.y - p.y) / length};
        for (float t = 0; t < length; t += step)
        {
            const float e = std::min(length, t + step * .6f);
            dl()->AddLine({p.x + d.x * t, p.y + d.y * t}, {p.x + d.x * e, p.y + d.y * e}, c, 2 * s);
        }
    };
    dashes(a, {b.x, a.y});
    dashes({b.x, a.y}, b);
    dashes(b, {a.x, b.y});
    dashes({a.x, b.y}, a);
    const ImVec2 mid{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
    ui::draw_icon(dl(), ui::Icon::Plus, {mid.x, mid.y - 18 * s}, 26 * s, kSteelText);
    const auto t = type(Face::Semi, 18);
    text_within(t, {std::max(a.x + 6 * s, mid.x - width(t, name) * .5f), mid.y + 2 * s}, 30 * s, b.x - 6 * s, kSteelText, name);
    return hit;
}
/* Short note on a dark tag. */
inline void tag(ImVec2 p, const std::string &note)
{
    const float s = sc();
    const auto t = type(Face::Body, 16);
    fill(p, {p.x + width(t, note) + 20 * s, p.y + 28 * s}, rgb(0x101114, 235), 3 * s);
    text(t, {p.x + 10 * s, p.y}, 28 * s, kSteelText, note);
}
inline float tag_width(const std::string &note)
{
    return width(type(Face::Body, 16), note) + 20 * sc();
}
/* The strip at the foot of the page: a dot in the colour of the state, and 1 sentence. */
inline void status(const std::string &note, ImU32 dot, float h)
{
    const float s = sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos(), b{p.x + w, p.y + h};
    fill(p, b, rgb(0x1e2025));
    dl()->AddCircleFilled({p.x + 18 * s, p.y + h * .5f}, 4.5f * s, dot);
    text_within(type(Face::Body, 16), {p.x + 32 * s, p.y}, h, b.x - 12 * s, kSideText, note);
    ImGui::Dummy({w, h});
    if (ImGui::IsItemHovered() && note.size() > 80)
        ImGui::SetTooltip("%s", note.c_str());
}
} // namespace reshader_look
