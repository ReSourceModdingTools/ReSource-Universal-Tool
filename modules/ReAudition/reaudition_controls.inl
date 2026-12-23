// Compact controls shared by the dock, DSP rack and console.
using Icon = ui::Icon;
static constexpr ImU32 lightGold = IM_COL32(241, 210, 122, 255), bronze = IM_COL32(138, 106, 30, 255),
                       muted = IM_COL32(143, 138, 126, 255), trackColor = IM_COL32(31, 31, 35, 255);
static void playhead(float x, float y, float bottom)
{
    auto d = ImGui::GetWindowDrawList();
    for (float width : {14.f, 8.f, 4.f})
        d->AddLine({x, y}, {x, bottom}, ui::with_alpha(lightGold, .055f), width);
    d->AddLine({x, y}, {x, bottom}, lightGold, 2);
}
static void meterBar(float x, float y, float h, float level, float w = 8)
{
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled({x, y}, {x + w, y + h}, IM_COL32(27, 27, 30, 255), 2);
    float top = y + h * (1 - std::clamp(level, 0.f, 1.f));
    if (top >= y + h)
        return;
    d->PushClipRect({x, top}, {x + w, y + h}, true);
    auto segment = [&](float from, float to, ImU32 a, ImU32 b) {
        d->AddRectFilledMultiColor({x, y + h * from}, {x + w, y + h * to}, a, a, b, b);
    };
    segment(0, .15f, red, lightGold);
    segment(.15f, .35f, lightGold, gold);
    segment(.35f, 1, gold, bronze);
    d->PopClipRect();
    d->AddLine({x - 1, top}, {x + w + 1, top}, lightGold, 2);
}
static ImU32 accent()
{
    return gold;
}
static ImU32 tint(ImU32 c, float opacity)
{
    return ui::with_alpha(c, opacity);
}
static ImU32 hue(int i)
{
    constexpr ImU32 colors[] = {gold, IM_COL32(244, 147, 56, 255), red, IM_COL32(206, 133, 211, 255), blue, green};
    return colors[i % 6];
}
static String number(float value, const char *format = "%.2f")
{
    char s[64];
    std::snprintf(s, sizeof s, format, value);
    return s;
}
static String compact(float v)
{
    if (std::abs(v) >= 1000)
        return number(v / 1000, "%.1fk");
    return number(v, std::abs(v) >= 10 ? "%.0f" : v == std::round(v) ? "%.0f" : "%.2f");
}
static void labelAt(ImVec2 p, float width, float height, const String &text, ImU32 color, float align = 0)
{
    using namespace ImGui;
    if (width <= 0)
        return;
    const char *start = text.c_str();
    float len = CalcTextSize(start).x;
    auto d = GetWindowDrawList();
    p.y += std::floor((height - GetFontSize()) * .5f);
    if (len > width)
    {
        const char *end = start;
        float dots = CalcTextSize("...").x;
        auto size = GetFont()->CalcTextSizeA(GetFontSize(), std::max(1.f, width - dots), 0, start, nullptr, &end);
        d->AddText(p, color, start, end);
        if (width >= dots)
            d->AddText({p.x + size.x, p.y}, color, "...");
    }
    else
        d->AddText({p.x + std::floor((width - len) * align), p.y}, color, start);
}
static bool bankButton()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = CalcTextSize("Generate bank").x + 42;
    bool pressed = InvisibleButton("Generate bank", {width, 28});
    GetWindowDrawList()->AddRectFilled(p, GetItemRectMax(), IsItemHovered() ? IM_COL32(241, 201, 87, 255) : gold, 4);
    ui::draw_icon(GetWindowDrawList(), Icon::Download, {p.x + 15, p.y + 14}, 16, IM_COL32(17, 17, 19, 255));
    labelAt({p.x + 29, p.y}, width - 29, 28, "Generate bank", IM_COL32(17, 17, 19, 255));
    return pressed;
}
static void next()
{
    ImGui::SameLine();
}
static bool pick(const char *label, bool active = false, float width = 0, Icon icon = Icon::None, float h = 27,
                 float reserve = 0)
{
    using namespace ImGui;
    auto &t = ui::tok();
    float avail = GetContentRegionAvail().x;
    bool row = width < 0;
    float text = CalcTextSize(label).x, pad = icon == Icon::None ? 0.f : 20.f;
    float w = std::max(1.f, std::min(avail, row ? avail : width > 0 ? width : text + pad + 13));
    auto p = GetCursorScreenPos();
    PushID(label);
    bool clicked = InvisibleButton("##action", {w, h});
    PopID();
    auto d = GetWindowDrawList();
    if (active || IsItemHovered())
        d->AddRectFilled(p, GetItemRectMax(), active ? tint(accent(), .15f) : t.hover, 4);
    if (active && row)
        d->AddRectFilled(p, {p.x + 2, p.y + h}, accent());
    auto col = active || row || IsItemHovered() ? ink : muted;
    if (pad)
        ui::draw_icon(d, icon, {p.x + 14, p.y + h * .5f}, 16, active ? accent() : col);
    labelAt({p.x + 6 + pad, p.y}, w - 12 - pad - reserve, h, label, col, row || pad ? 0.f : .5f);
    if (text > w - 12 - pad - reserve)
        SetItemTooltip("%s", label);
    return clicked;
}
static void toggle(const char *label, bool &v)
{
    if (pick(label, v))
        v = !v;
}
static void checkItem(const char *label, bool &v)
{
    if (ui::icon_button("check", v ? Icon::Check : Icon::Plus, label, v, v ? ui::Tone::Warn : ui::Tone::Dim))
        v = !v;
    if (*label)
    {
        next();
        if (pick(label, false, -1))
            v = !v;
    }
}
// speed 0 drags the whole range across 600 px; wide format ranges (delays) pass a per-unit speed.
static bool edit(const char *label, float &v, float lo, float hi, const char *fmt = "%.2f", float speed = 0)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float w = GetContentRegionAvail().x, field = std::min(w * .53f, 106.f);
    float h = GetFrameHeight();
    labelAt(p, w - field - 6, h, label, ui::tok().dim);
    if (IsMouseHoveringRect(p, {p.x + w - field, p.y + h}) && IsWindowHovered() &&
        CalcTextSize(label).x > w - field - 6)
        SetTooltip("%s", label);
    SetCursorPosX(GetCursorPosX() + w - field);
    SetNextItemWidth(field);
    bool changed = DragFloat((String("##") + label).c_str(), &v, speed > 0 ? speed : (hi - lo) / 600, lo, hi, fmt,
                             ImGuiSliderFlags_AlwaysClamp);
    auto a = GetItemRectMin(), b = GetItemRectMax();
    GetWindowDrawList()->AddLine({a.x, b.y},
                                 {a.x + field * std::clamp((v - lo) / std::max(.000001f, hi - lo), 0.f, 1.f), b.y},
                                 IsItemActive() ? accent() : gold, 2);
    return changed;
}
static void dial(ImVec2 center, float value, ImU32 color, float r = 12)
{
    auto d = ImGui::GetWindowDrawList();
    float angle = 2.35f + 4.72f * std::clamp(value, 0.f, 1.f);
    d->AddCircleFilled(center, r, IM_COL32(24, 24, 27, 255));
    d->AddCircle(center, r, trackColor, 32, 2);
    d->PathArcTo(center, r, 2.35f, 7.07f, 32);
    d->PathStroke(IM_COL32(44, 44, 49, 255), 0, 3);
    if (angle > 2.36f)
    {
        d->PathArcTo(center, r, 2.35f, angle, 32);
        d->PathStroke(color, 0, 3);
    }
    d->AddLine({center.x + r * .32f * std::cos(angle), center.y + r * .32f * std::sin(angle)},
               {center.x + (r - 3) * std::cos(angle), center.y + (r - 4) * std::sin(angle)}, ui::tok().text, 2);
}
// Typed value entry shared by every dial and knob: the "value" popup a double click opens, drawn in the caller's ID
// scope. ImGui's scalar inputs reject ImGuiInputTextFlags_EnterReturnsTrue (InputScalar asserts on it), so the field
// edits a pending copy and the value is taken when the edit is committed (Enter, Tab or a click elsewhere in the
// popup). Escape, or closing the popup without committing, leaves the value as it was.
static void valuePopup(const char *label, float &value, float low, float high)
{
    using namespace ImGui;
    static float pending = 0;
    static bool typing = false, cancelled = false;
    if (!BeginPopup("value"))
        return;
    if (IsWindowAppearing())
    {
        pending = value;
        typing = cancelled = false;
        SetKeyboardFocusHere();
    }
    SetNextItemWidth(130);
    InputFloat(label, &pending, 0, 0, "%.3f");
    // Escape makes the field restore its text and deactivate; that is not a commit.
    if (typing && IsKeyPressed(ImGuiKey_Escape, false))
        cancelled = true;
    typing = IsItemActive();
    if (IsItemDeactivated())
    {
        if (IsItemDeactivatedAfterEdit() && !cancelled && std::isfinite(pending))
            value = std::clamp(pending, low, high);
        CloseCurrentPopup();
    }
    EndPopup();
}
static bool knob(const char *id, float &v, float lo, float hi, float w, ImU32 color, const char *caption,
                 bool log = false)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    PushID(id);
    InvisibleButton("dial", {std::max(1.f, w), caption ? 65.f : 39.f});
    bool active = IsItemActive();
    if (IsItemHovered() && IsMouseDoubleClicked(0))
        OpenPopup("value");
    float u = log ? std::log(v / lo) / std::log(hi / lo) : (v - lo) / (hi - lo);
    if (active && IsMouseDragging(0, 0))
    {
        u = std::clamp(u - GetIO().MouseDelta.y * (GetIO().KeyShift ? .001f : .006f), 0.f, 1.f);
        v = log ? lo * std::pow(hi / lo, u) : std::lerp(lo, hi, u);
    }
    dial({p.x + w / 2, p.y + (caption ? 15 : 11)}, u, color, caption ? 13.f : 9.f);
    ui::push_font_mono();
    labelAt({p.x, p.y + (caption ? 30 : 22)}, w, 17, compact(v), ink, .5f);
    ui::pop_font();
    if (caption)
        labelAt({p.x, p.y + 47}, w, 18, caption, ui::tok().dim, .5f);
    if (IsItemHovered() && !IsItemActive())
        SetTooltip("%s   %.2f", id, v);
    valuePopup(id, v, lo, hi);
    PopID();
    return active;
}
static bool fader(float &v, float lo, float hi, float w, float h, ImU32 color, bool fixed = false, bool bipolar = false)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    InvisibleButton("fader", {std::max(1.f, w), std::max(1.f, h)});
    bool changed = IsItemActive();
    float x = p.x + w / 2, bottom = p.y + h - 6, travel = h - 12;
    auto pos = [&](float value) {
        float u = lo == gainFloorDb && !bipolar
                      ? (value < -24 ? .2f * (value + 96) / 72 : .2f + .8f * (value + 24) / (hi + 24))
                  : bipolar ? (value < -12 ? .1f * (value + 96) / 84 : .5f + value / 30)
                            : (value - lo) / (hi - lo);
        return bottom - travel * std::clamp(u, 0.f, 1.f);
    };
    if (changed)
    {
        float u = std::clamp((bottom - GetIO().MousePos.y) / travel, 0.f, 1.f);
        v = lo == gainFloorDb && !bipolar ? (u < .2f ? -96 + 360 * u : -24 + (hi + 24) * (u - .2f) / .8f)
            : bipolar                     ? std::clamp(u < .1f ? -96 + 840 * u : 30 * (u - .5f), lo, hi)
                                          : std::lerp(lo, hi, u);
    }
    float y = fixed && !changed ? p.y + h * .5f : pos(v);
    auto d = GetWindowDrawList();
    d->AddRectFilled({x - 3, p.y}, {x + 3, bottom + 6}, trackColor, 3);
    if (!fixed && !bipolar)
    {
        for (float db : {6.f, 0.f, -12.f, -24.f, -48.f})
            if (db <= hi)
                d->AddLine({x + 7, pos(db)}, {x + 12, pos(db)}, muted);
        d->AddRectFilled({x - 12, y - 6}, {x + 12, y + 6}, IM_COL32(58, 58, 64, 255), 3);
        d->AddLine({x - 11, y - 5}, {x + 11, y - 5}, color, 2);
    }
    else
    {
        if (!fixed)
            d->AddLine({x, pos(0)}, {x, y}, color, 4);
        d->AddRectFilled({x - 10, y - 5}, {x + 10, y + 5}, fixed ? IM_COL32(58, 58, 64, 255) : ink, 2);
    }
    if (IsItemHovered() && !IsItemActive())
        SetTooltip(fixed ? "%.0f Hz" : "%.1f dB", v);
    return changed;
}

static void bandSlider(const char *label, float &v, float low, float high, const char *format, bool log = false)
{
    using namespace ImGui;
    PushID(label);
    auto top = GetCursorScreenPos();
    labelAt(top, 64, 28, label, ui::tok().dim);
    SetCursorPosX(GetCursorPosX() + 66);
    float w = std::max(30.f, GetContentRegionAvail().x - 95);
    auto a = GetCursorScreenPos();
    InvisibleButton("track", {w, 28});
    float u = log ? std::log(v / low) / std::log(high / low) : (v - low) / (high - low);
    if (IsItemActive())
    {
        u = std::clamp((GetIO().MousePos.x - a.x) / w, 0.f, 1.f);
        v = log ? low * std::pow(high / low, u) : std::lerp(low, high, u);
    }
    auto d = GetWindowDrawList();
    ImVec2 handle{a.x + w * u, a.y + 14};
    d->AddLine({a.x, handle.y}, {a.x + w, handle.y}, ui::tok().line, 4);
    d->AddLine({a.x, handle.y}, handle, gold, 4);
    d->AddCircleFilled(handle, 7, gold);
    d->AddCircleFilled(handle, 5, ui::tok().text);
    next();
    SetNextItemWidth(88);
    DragFloat("##value", &v, (high - low) / 600, low, high, format, ImGuiSliderFlags_AlwaysClamp);
    PopID();
}
