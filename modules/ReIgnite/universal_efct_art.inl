// ReIgnite's look: steel bench, bone plates, the fuse cord and its spark, and the small controls every ReIgnite panel
// shares. Included inside EfctEditorWorkspace. Sizes are pixels at UI scale 1 unless a value is a screen point.
namespace art
{
using namespace plate;
constexpr ImU32 kAccent = rgb(0xe0773c), kHover = rgb(0xf08d55), kHot = rgb(0xfecb7a), kOnAccent = rgb(0x241106),
                kOnAccentDim = rgb(0x3a1a08), kPanel = rgb(0x1e2025), kRaised = rgb(0x26292f), kLine = rgb(0x2b2e34),
                kAside = rgb(0x2a2d33), kWork = rgb(0x22252a), kPage = rgb(0x16181c), kBorder = rgb(0x24272b),
                kText = rgb(0xe2e4e8), kDim = rgb(0xa1a8b4), kOk = rgb(0x4fc383), kDark = rgb(0x2c3035),
                kControl = rgb(0x33373e), kControlHover = rgb(0x424750), kField = rgb(0x1d2024), kRow = rgb(0x30343b),
                kRowHover = rgb(0x3d424b), kStage = rgb(0x0a0b0e), kWarn = rgb(0xf0bd4a), kErr = rgb(0xee6a5d),
                kGoldWash = rgb(0xf0bd4a, 102), kGlass = rgb(0x1b1c20, 235);
// One colour per operator group, in the storage order of EfctElement::groups.
constexpr ImU32 kGroupColors[] = {rgb(0x6ba8f5), rgb(0x86cc74), rgb(0xee7d74), rgb(0xe9b44c), rgb(0xb893ea), rgb(0x58c9c0)};
static_assert(std::size(kGroupColors) == std::size_t(kGroups), "every EFCT group needs a colour");

inline Type body(float px = 19)
{
    return type(Face::Body, px);
}
inline Type semi(float px = 19)
{
    return type(Face::Semi, px);
}
inline Type saira(float px)
{
    return type(Face::Saira, px);
}
inline ImVec2 centre(ImVec2 a, ImVec2 b)
{
    return {(a.x + b.x) * .5f, (a.y + b.y) * .5f};
}
inline void text_right(const Type &t, float right, float y, float line, ImU32 c, const std::string &s)
{
    text(t, {right - width(t, s), y}, line, c, s);
}
inline void steel(ImVec2 a, ImVec2 b)
{
    gradient(plate_shape(a, b, 0), a, b, 165, {{0, 0x7b8286}, {.4f, 0x5f666b}, {1, 0x474d52}});
}
// Plate with both top corners cut, the shape of the start page's box and cards.
inline Points tag_shape(ImVec2 a, ImVec2 b, float top, float bottomRight = 0)
{
    Points p{{a.x, a.y + top}, {a.x + top, a.y}, {b.x - top, a.y}, {b.x, a.y + top}};
    if (bottomRight > 0)
        p.insert(p.end(), {{b.x, b.y - bottomRight}, {b.x - bottomRight, b.y}});
    else
        p.push_back(b);
    p.push_back({a.x, b.y});
    return p;
}
// Plate with its top left and bottom right corners cut, the shape of the inspector plates.
inline Points sheet_shape(ImVec2 a, ImVec2 b, float topLeft, float topRight, float bottomRight)
{
    Points p;
    if (topLeft > 0)
        p.insert(p.end(), {{a.x, a.y + topLeft}, {a.x + topLeft, a.y}});
    else
        p.push_back(a);
    if (topRight > 0)
        p.insert(p.end(), {{b.x - topRight, a.y}, {b.x, a.y + topRight}});
    else
        p.push_back({b.x, a.y});
    if (bottomRight > 0)
        p.insert(p.end(), {{b.x, b.y - bottomRight}, {b.x - bottomRight, b.y}});
    else
        p.push_back(b);
    p.push_back({a.x, b.y});
    return p;
}
// Twisted fuse cord. The strands cross the cord at 62 degrees and repeat every 14 pixels across the strand.
inline void cord(ImVec2 a, ImVec2 b, bool burnt = false)
{
    const bool vertical = b.y - a.y > b.x - a.x;
    const float s = sc(), run = vertical ? b.y - a.y : b.x - a.x, thick = vertical ? b.x - a.x : b.y - a.y;
    const float along = 1 / std::sin(62 * IM_PI / 180), slant = thick / std::tan(62 * IM_PI / 180);
    const float x0 = vertical ? a.y : a.x, y0 = vertical ? a.x : a.y;
    auto point = [&](float x, float y) { return vertical ? ImVec2{y, x} : ImVec2{x, y}; };
    auto *d = dl();
    if (run <= 0)
        return;
    d->AddRectFilled(vertical ? ImVec2{a.x + 2 * s, a.y} : ImVec2{a.x, a.y + 2 * s},
                     vertical ? ImVec2{b.x + 3 * s, b.y} : ImVec2{b.x, b.y + 4 * s}, rgb(0, 90), thick * .5f);
    struct Strand
    {
        float from, to;
        unsigned color, ash;
    };
    static constexpr Strand strands[] = {
        {5, 7, 0xb9772f, 0x4d4945}, {7, 12, 0xf0a84a, 0x5c5752}, {12, 14, 0x6d4018, 0x3a3734}};
    d->PushClipRect(a, b, true);
    d->AddRectFilled(a, b, rgb(burnt ? 0x6b6660 : 0xfecb7a));
    const float period = 14 * along * s;
    for (float x = x0 - slant; x < x0 + run; x += period)
        for (const auto &strand : strands)
        {
            const float l = x + strand.from * along * s, r = x + strand.to * along * s;
            const ImVec2 q[4] = {point(l, y0), point(r, y0), point(r + slant, y0 + thick), point(l + slant, y0 + thick)};
            const ImU32 c = rgb(burnt ? strand.ash : strand.color);
            if (vertical)
                d->AddQuadFilled(q[0], q[3], q[2], q[1], c);
            else
                d->AddQuadFilled(q[0], q[1], q[2], q[3], c);
        }
    const float edge = thick / 6;
    d->AddRectFilled(point(x0, y0), point(x0 + run, y0 + edge), rgb(0xffffff, 80));
    d->AddRectFilled(point(x0, y0 + thick - edge), point(x0 + run, y0 + thick), rgb(0, 90));
    d->PopClipRect();
}
// Round glow whose colour runs through the stops from the middle to the rim.
struct GlowStop
{
    float t;
    ImU32 color;
};
inline void glow(ImVec2 c, float radius, std::initializer_list<GlowStop> stops)
{
    auto *d = dl();
    constexpr int kSides = 40;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    for (auto at = stops.begin(); at + 1 != stops.end(); ++at)
        for (int i = 0; i < kSides; ++i)
        {
            const float p = float(i) * 2 * IM_PI / kSides, q = float(i + 1) * 2 * IM_PI / kSides;
            d->PrimReserve(6, 4);
            const auto first = ImDrawIdx(d->_VtxCurrentIdx);
            for (int k : {0, 1, 2, 0, 2, 3})
                d->PrimWriteIdx(ImDrawIdx(first + k));
            const auto put = [&](float angle, const GlowStop &stop) {
                d->PrimWriteVtx({c.x + std::cos(angle) * radius * stop.t, c.y + std::sin(angle) * radius * stop.t}, uv,
                                stop.color);
            };
            put(p, at[0]);
            put(p, at[1]);
            put(q, at[1]);
            put(q, at[0]);
        }
}
inline void spark(ImVec2 c, float size = 1)
{
    const float s = sc() * size;
    glow(c, 46 * s, {{0, rgb(0xffffff)}, {.22f, rgb(0xffe9b0)}, {.45f, rgb(0xff9a3c, 170)}, {1, rgb(0xff6a1a, 0)}});
    static constexpr float lengths[] = {50, 26, 38, 22};
    for (int k = 0; k < 16; ++k)
    {
        const float a = float(k) * IM_PI / 8, r = lengths[k % 4] * s, x = std::cos(a), y = std::sin(a);
        dl()->AddLine({c.x + x * 9 * s, c.y + y * 9 * s}, {c.x + x * r, c.y + y * r}, rgb(0xffe3a1),
                      (k % 2 ? 1.5f : 2.5f) * s);
    }
}

// ---- small controls, placed at a screen point ------------------------------------------------------------------------
inline bool hovered()
{
    return ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
}
inline ImU32 faded(ImU32 c, bool enabled)
{
    return enabled ? c : ui::with_alpha(c, .4f);
}
inline float check_width(const std::string &label)
{
    return width(body(), label) + 46 * sc();
}
inline bool check(const char *id, const std::string &label, ImVec2 p, bool on, bool enabled = true, float height = 36,
                  ImU32 color = kText, float px = 19)
{
    const float s = sc(), h = height * s;
    const ImVec2 b{p.x + width(body(px), label) + 46 * s, p.y + h};
    const bool hit = area(id, p, b, enabled);
    const ImVec2 box{p.x + 4 * s, p.y + (h - 24 * s) * .5f};
    fill(box, at(box, 24, 24), faded(enabled && hovered() ? rgb(0x2a2d33) : rgb(0x17191d), enabled), 4 * s);
    if (on)
        ui::draw_icon(dl(), kit::Icon::Check, at(box, 12, 12), 16 * s, faded(kHover, enabled));
    text(body(px), {p.x + 36 * s, p.y}, h, faded(color, enabled), label);
    return hit;
}
struct ButtonLook
{
    ImU32 fill, hover, text;
    Face face = Face::Body;
    float px = 19;
    kit::Icon icon = kit::Icon::None;
};
constexpr ButtonLook kAccentButton{kAccent, kHover, kOnAccent, Face::Semi}, kPlainButton{kControl, kControlHover, kText},
    kDarkButton{kDark, rgb(0x3a3f45), kText}, kBareButton{rgb(0, 0), rgb(0xffffff, 20), kText};
inline float push_width(const std::string &label, const ButtonLook &look, float pad = 14)
{
    const float s = sc();
    const float icon = look.icon == kit::Icon::None ? 0 : (label.empty() ? 18.f : 27.f) * s;
    return width(type(look.face, look.px), label) + icon + 2 * pad * s;
}
// Button of an exact size (screen pixels). cut: top right and bottom left corners cut instead of rounded.
inline bool push(const char *id, const std::string &label, ImVec2 a, ImVec2 size, const ButtonLook &look,
                 bool enabled = true, float cut = 0)
{
    const float s = sc();
    const ImVec2 b{a.x + size.x, a.y + size.y};
    const bool hit = area(id, a, b, enabled);
    RSR_TUT_TARGET_N("reignite.button.", id);
    const ImU32 c = faded(enabled && hovered() ? look.hover : look.fill, enabled);
    if (cut > 0)
        fill(plate_shape(a, b, cut * s, cut * s), c);
    else
        fill(a, b, c, 5 * s);
    const auto t = type(look.face, look.px);
    const float icon = look.icon == kit::Icon::None ? 0 : 18 * s, gap = icon && !label.empty() ? 9 * s : 0;
    const float w = width(t, label), room = size.x - 8 * s - icon - gap, x = a.x + std::max(4 * s, (size.x - std::min(w, room) - icon - gap) * .5f);
    if (icon)
        ui::draw_icon(dl(), look.icon, {x + icon * .5f, (a.y + b.y) * .5f}, icon, faded(look.text, enabled));
    if (!label.empty())
        text_within(t, {x + icon + gap, a.y}, size.y, b.x - 4 * s, faded(look.text, enabled), label);
    return hit;
}
// Tab with the accent underline. Returns the next free x through p.
inline bool tab(const char *label, ImVec2 a, ImVec2 size, bool on, int badge = 0, ImU32 badgeColor = kWarn)
{
    const float s = sc();
    const ImVec2 b{a.x + size.x, a.y + size.y};
    const bool hit = area(label, a, b);
    if (on || hovered())
        fill(a, b, on ? rgb(0x474c56) : rgb(0xffffff, 16), 5 * s);
    if (on)
        fill({a.x, b.y - 3 * s}, b, kAccent, 2 * s);
    const float w = width(body(), label), extra = badge ? 26 * s : 0, x = a.x + (size.x - w - extra) * .5f;
    text(body(), {x, a.y}, size.y, on ? rgb(0xffffff) : rgb(0xc9ccd2), label);
    if (badge)
    {
        const std::string n = std::to_string(badge);
        const ImVec2 m{x + w + 8 * s, a.y + size.y * .5f - 10 * s};
        fill(m, at(m, 20, 20), badgeColor, 10 * s);
        text(semi(14), {m.x + (20 * s - width(semi(14), n)) * .5f, m.y}, 20 * s, kInk, n);
    }
    return hit;
}
// ImGui input in the page's field style: 36 pixels high at p.
struct FieldStyle
{
    explicit FieldStyle(float height = 36, float px = 19, Face face = Face::Body)
    {
        const auto t = type(face, px);
        const float s = sc();
        ImGui::PushFont(t.font, t.size);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {10 * s, std::max(1.f, (height * s - ImGui::GetFontSize()) * .5f)});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * s);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, kField);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, rgb(0x24282d));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, rgb(0x24282d));
        ImGui::PushStyleColor(ImGuiCol_Border, rgb(0x454a53));
        ImGui::PushStyleColor(ImGuiCol_Text, kText);
        ImGui::PushStyleColor(ImGuiCol_Button, rgb(0, 0));
    }
    ~FieldStyle()
    {
        ImGui::PopStyleColor(6);
        ImGui::PopStyleVar(3);
        ImGui::PopFont();
    }
    FieldStyle(const FieldStyle &) = delete;
    FieldStyle &operator=(const FieldStyle &) = delete;
};
inline bool input(const char *id, const char *hint, std::string *value, ImVec2 p, float w, bool focus = false,
                  bool search = false, Face face = Face::Body)
{
    const float s = sc();
    FieldStyle style(36, 19, face);
    if (search)
    {
        const float height = ImGui::GetFrameHeight();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {38 * s, ImGui::GetStyle().FramePadding.y});
        ImGui::SetCursorScreenPos(p);
        ImGui::SetNextItemWidth(w);
        if (focus)
            ImGui::SetKeyboardFocusHere();
        const bool changed = ImGui::InputTextWithHint(id, hint, value);
        ImGui::PopStyleVar();
        ui::draw_icon(dl(), kit::Icon::Search, {p.x + 20 * s, p.y + height * .5f}, 16 * s, kDim);
        return changed;
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::SetNextItemWidth(w);
    if (focus)
        ImGui::SetKeyboardFocusHere();
    return ImGui::InputTextWithHint(id, hint, value);
}
// Drag value drawn left aligned as plain page text; a double click types into it like any ImGui drag.
template <class Drag>
bool drag_text(const char *id, const std::string &shown, ImVec2 p, float w, float line, const Type &t, ImU32 c, Drag &&drag)
{
    ImGui::SetCursorScreenPos(p);
    ImGui::PushFont(t.font, t.size);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, std::max(0.f, (line - t.size) * .5f)});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    const bool typing = ImGui::TempInputIsActive(ImGui::GetID(id));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, rgb(0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui::with_alpha(c, .10f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ui::with_alpha(c, .16f));
    ImGui::PushStyleColor(ImGuiCol_Text, typing ? c : rgb(0, 0));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ui::with_alpha(kAccent, .5f));
    ImGui::SetNextItemWidth(w);
    const bool changed = drag(id);
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    if (!typing)
        text_within(t, p, line, p.x + w, c, shown);
    return changed;
}
inline std::string format(const char *f, ...)
{
    char out[512];
    va_list args;
    va_start(args, f);
    std::vsnprintf(out, sizeof(out), f, args);
    va_end(args);
    return out;
}
// 1200 -> "1,200".
inline std::string grouped(std::size_t n)
{
    std::string out = std::to_string(n);
    for (int i = int(out.size()) - 3; i > 0; i -= 3)
        out.insert(std::size_t(i), ",");
    return out;
}
inline std::string counted(std::size_t n, const char *one, const char *many)
{
    return grouped(n) + " " + (n == 1 ? one : many);
}
// List row of a side panel: strip, optional picture, label, dim text at the right. Selected rows turn bone.
struct Row
{
    std::string label, right;
    ImU32 strip = kAccent, rightColor = kDim, labelColor = kText;
    bool selected = false;
    int chevron = -1; // 0 closed, 1 open
    float height = 36;
};
inline bool row(const char *id, ImVec2 a, float w, const Row &r)
{
    const float s = sc();
    const ImVec2 b{a.x + w, a.y + r.height * s};
    const bool hit = area(id, a, b);
    if (r.selected)
        bone(plate_shape(a, b, 0), a, b);
    else
        fill(a, b, hovered() ? rgb(0x383c44) : kField);
    fill(a, {a.x + 6 * s, b.y}, r.strip);
    float x = a.x + 16 * s;
    if (r.chevron >= 0)
    {
        ui::draw_icon(dl(), r.chevron ? kit::Icon::ChevronDown : kit::Icon::ChevronRight, {a.x + 26 * s, (a.y + b.y) * .5f},
                      12 * s, r.selected ? kInk : kDim);
        x = a.x + 44 * s;
    }
    const auto t = r.selected ? semi(18) : body(18), side = body(16);
    const float rightW = r.right.empty() ? 0 : std::min(width(side, r.right), w * .5f);
    text_within(t, {x, a.y}, b.y - a.y, b.x - 18 * s - rightW, r.selected ? kInk : r.labelColor, r.label);
    if (rightW > 0)
        text_within(side, {b.x - 10 * s - rightW, a.y}, b.y - a.y, b.x - 8 * s, r.selected ? kInkDim : r.rightColor, r.right);
    return hit;
}
// Vertical flow for side panels: every part takes the full width and moves the pen down.
struct Column
{
    ImVec2 p;
    float w;
    explicit Column(float right = 0) : p(ImGui::GetCursorScreenPos()), w(std::max(1.f, ImGui::GetContentRegionAvail().x - right)) {}
    void space(float h) { p.y += h * sc(); }
    // Reserves what was drawn, so the window scrolls over it.
    void end(float extra = 0)
    {
        ImGui::SetCursorScreenPos({p.x, p.y + extra * sc()});
        ImGui::Dummy({1, 1});
    }
    void heading(const std::string &title, const std::string &right = {}, bool first = false)
    {
        const float s = sc();
        if (!first)
            p.y += 16 * s;
        const float rw = right.empty() ? 0 : std::min(width(body(16), right) + 2 * s, w * .6f);
        text_within(saira(20), p, 24 * s, p.x + w - rw - 8 * s, kWhite, title);
        if (rw > 0)
            text_within(body(16), {p.x + w - rw, p.y}, 24 * s, p.x + w, kDim, right);
        p.y += 32 * s;
    }
    void lines(const std::string &value, ImU32 c = kDim, float px = 17)
    {
        const float s = sc(), line = (px + 6) * s;
        for (const auto &l : wrap(body(px), value, w, true))
        {
            text(body(px), p, line, c, l);
            p.y += line;
        }
        p.y += 4 * s;
    }
    void note(const std::string &title, const std::string &value, ImU32 strip = kGold)
    {
        const float s = sc(), room = w - 28 * s;
        const auto rows = wrap(body(17), value, room, true);
        const float h = (20 + (title.empty() ? 0 : 26) + 24 * float(rows.size())) * s;
        fill(p, {p.x + w, p.y + h}, kField);
        fill(p, {p.x + 6 * s, p.y + h}, strip);
        float y = p.y + 10 * s;
        if (!title.empty())
        {
            text_within(saira(18), {p.x + 16 * s, y}, 26 * s, p.x + w - 8 * s, kWhite, title);
            y += 26 * s;
        }
        for (const auto &l : rows)
        {
            text(body(17), {p.x + 16 * s, y}, 24 * s, rgb(0xc9ccd2), l);
            y += 24 * s;
        }
        p.y += h + 8 * s;
    }
    bool line(const char *id, const Row &r)
    {
        const bool hit = row(id, p, w, r);
        p.y += (r.height + 4) * sc();
        return hit;
    }
    // Slider row: label, track with a bone knob, value that can be dragged or typed.
    bool slider(const char *label, float *value, float low, float high, const char *shown = "%.3f", bool enabled = true)
    {
        const float s = sc(), h = 36 * s, box = 78 * s, name = std::min(150 * s, w * .36f);
        ImGui::PushID(label);
        ImGui::BeginDisabled(!enabled);
        text_within(body(18), p, h, p.x + name - 6 * s, faded(kText, enabled), label);
        const ImVec2 a{p.x + name, p.y + 13 * s}, b{p.x + w - box - 12 * s, p.y + 23 * s};
        bool changed = false;
        area("##track", {a.x, p.y}, {b.x, p.y + h}, enabled);
        if (ImGui::IsItemActive() && b.x > a.x)
        {
            const float next = low + (high - low) * std::clamp((ImGui::GetIO().MousePos.x - a.x) / (b.x - a.x), 0.f, 1.f);
            changed = next != *value;
            *value = next;
        }
        const float x = a.x + (b.x - a.x) * std::clamp((*value - low) / (high - low), 0.f, 1.f);
        fill(a, b, rgb(0x17191d), 2 * s);
        fill(a, {x, b.y}, faded(kAccent, enabled), 2 * s);
        fill({x - 5 * s, p.y + 7 * s}, {x + 5 * s, p.y + 29 * s}, faded(kBone, enabled), 2 * s);
        {
            FieldStyle style(32, 16);
            ImGui::SetCursorScreenPos({p.x + w - box, p.y + 2 * s});
            ImGui::SetNextItemWidth(box);
            changed |= ImGui::DragFloat("##value", value, (high - low) * .002f, low, high, shown, ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        p.y += h + 4 * s;
        return changed;
    }
    bool color(const char *label, float *value, int channels)
    {
        const float s = sc(), h = 36 * s, name = std::min(150 * s, w * .36f);
        ImGui::PushID(label);
        text_within(body(18), p, h, p.x + name - 6 * s, kText, label);
        FieldStyle style(36, 17);
        ImGui::SetCursorScreenPos({p.x + name, p.y});
        ImGui::SetNextItemWidth(w - name);
        const ImGuiColorEditFlags flags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaPreviewHalf;
        const bool changed = channels == 4 ? ImGui::ColorEdit4("##color", value, flags | ImGuiColorEditFlags_AlphaBar)
                                           : ImGui::ColorEdit3("##color", value, flags);
        ImGui::PopID();
        p.y += h + 4 * s;
        return changed;
    }
    bool check(const char *label, bool *value, bool enabled = true)
    {
        const bool hit = art::check(label, label, {p.x - 4 * sc(), p.y}, *value, enabled, 36, kText, 18);
        if (hit)
            *value = !*value;
        p.y += 38 * sc();
        return hit;
    }
};
} // namespace art
